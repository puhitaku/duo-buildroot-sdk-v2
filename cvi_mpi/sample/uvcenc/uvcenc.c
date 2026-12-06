/*
 * uvcenc: encode the MJPEG stream of a UVC camera with the CV181x codecs and
 * write the H.264/H.265 elementary stream (Annex B) to stdout.
 *
 * MJPEG -> VDEC -> VPSS -> VENC, with the three bound in hardware: the CPU
 * only hands JPEG frames to VDEC and copies the encoded stream out.
 *
 * By default the output has a constant frame rate: at every tick the newest
 * camera frame is encoded, again if the camera has not sent a new one, since
 * auto exposure slows the camera down in a dim scene.
 */

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <glob.h>
#include <limits.h>
#include <linux/videodev2.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cvi_buffer.h"
#include "cvi_sys.h"
#include "cvi_vb.h"
#include "cvi_vdec.h"
#include "cvi_venc.h"
#include "cvi_vpss.h"

#define VDEC_CHN 0
#define VPSS_GRP 0
#define VPSS_CHN_OUT 0
#define VENC_CHN 0
#define V4L2_BUFS 4
/*
 * 2560x1440 and 2880x1920 stalled the pipeline, and the codec driver oopsed
 * when uvcenc tore it down.
 */
#define MAX_WIDTH 1920
#define MAX_HEIGHT 1080

struct opts {
	const char *device;
	const char *file;
	unsigned int width, height, fps;
	unsigned int out_width, out_height;
	PAYLOAD_TYPE_E codec;
	enum { RC_VBR, RC_CBR } rc;
	unsigned int kbps, gop_sec, frames;
	int mirror, flip;
	int vfr, verbose;
};

struct source {
	/* V4L2 */
	int fd;
	void *maps[V4L2_BUFS];
	struct v4l2_buffer cur;
	/* File */
	unsigned char *data;
	size_t *offsets;
	size_t count, next;
};

/* The newest camera frame, for the constant frame rate. */
static struct {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	unsigned char *buf;
	unsigned int len, cap;
	unsigned long seq;
	double time;
} latest = { .lock = PTHREAD_MUTEX_INITIALIZER, .cond = PTHREAD_COND_INITIALIZER };

static volatile sig_atomic_t stop;
/* Set where uvcenc stops on an error rather than on a signal or a closed pipe. */
static volatile int failed;
static unsigned long frames_cam, frames_in, frames_dup, frames_bad, frames_out;
static unsigned long long bytes_out;

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int xioctl(int fd, unsigned long req, void *arg)
{
	int ret;

	do {
		ret = ioctl(fd, req, arg);
	} while (ret < 0 && errno == EINTR);
	return ret;
}

static int size_ok(unsigned int w, unsigned int h)
{
	return w >= VPSS_MIN_IMAGE_WIDTH && h >= VPSS_MIN_IMAGE_HEIGHT &&
	       w <= MAX_WIDTH && h <= MAX_HEIGHT;
}

/* Whether a JPEG frame is baseline 4:2:2. 4:2:0 stalled the pipeline. */
static int jpeg_is_422(const unsigned char *p, unsigned int len)
{
	unsigned int i = 2;

	while (i + 4 <= len && p[i] == 0xff && p[i + 1] != 0xda) {
		if (p[i + 1] == 0xc0 || p[i + 1] == 0xc1)
			return i + 18 <= len && p[i + 9] == 3 &&
			       p[i + 11] == 0x21 && p[i + 14] == 0x11 && p[i + 17] == 0x11;
		i += 2 + (p[i + 2] << 8 | p[i + 3]);
	}
	return 0;
}

/*
 * Whether a JPEG frame ends with EOI, after any padding. VDEC waits for the
 * rest of a truncated frame and then fails every frame after it.
 */
static int jpeg_complete(const unsigned char *p, unsigned int len)
{
	while (len > 2 && !p[len - 1])
		len--;
	return len > 2 && p[len - 2] == 0xff && p[len - 1] == 0xd9;
}

static void list_formats(const char *path)
{
	struct v4l2_capability cap;
	struct v4l2_fmtdesc fmt = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	int fd = open(path, O_RDWR);

	if (fd < 0) {
		perror(path);
		return;
	}
	if (xioctl(fd, VIDIOC_QUERYCAP, &cap) < 0 ||
	    !((cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities) &
	      V4L2_CAP_VIDEO_CAPTURE)) {
		close(fd);
		return;
	}
	printf("%s: %s\n", path, cap.card);
	for (; !xioctl(fd, VIDIOC_ENUM_FMT, &fmt); fmt.index++) {
		struct v4l2_frmsizeenum size = { .pixel_format = fmt.pixelformat };

		for (; !xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &size); size.index++) {
			struct v4l2_frmivalenum ival = {
				.pixel_format = fmt.pixelformat,
				.width = size.discrete.width,
				.height = size.discrete.height,
			};
			int ok;

			if (size.type != V4L2_FRMSIZE_TYPE_DISCRETE) {
				printf("    %.4s %ux%u to %ux%u\n", (char *)&fmt.pixelformat,
				       size.stepwise.min_width, size.stepwise.min_height,
				       size.stepwise.max_width, size.stepwise.max_height);
				break;
			}
			ok = fmt.pixelformat == V4L2_PIX_FMT_MJPEG &&
			     size_ok(size.discrete.width, size.discrete.height);
			printf("  %c %.4s %4ux%-4u", ok ? '*' : ' ', (char *)&fmt.pixelformat,
			       size.discrete.width, size.discrete.height);
			for (; !xioctl(fd, VIDIOC_ENUM_FRAMEINTERVALS, &ival); ival.index++)
				if (ival.type == V4L2_FRMIVAL_TYPE_DISCRETE)
					printf(" %g", (double)ival.discrete.denominator /
						      ival.discrete.numerator);
			printf(" fps\n");
		}
	}
	close(fd);
}

static int v4l2_open(struct source *src, const struct opts *o)
{
	struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	struct v4l2_streamparm parm = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	struct v4l2_requestbuffers req = {
		.count = V4L2_BUFS,
		.type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
		.memory = V4L2_MEMORY_MMAP,
	};
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	unsigned int i;

	src->fd = open(o->device, O_RDWR);
	if (src->fd < 0) {
		perror(o->device);
		return -1;
	}
	fmt.fmt.pix.width = o->width;
	fmt.fmt.pix.height = o->height;
	fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
	fmt.fmt.pix.field = V4L2_FIELD_ANY;
	/*
	 * go2rtc starts the next process before the previous one has let go of
	 * the camera. Waiting for the camera also keeps sys_init() from tearing
	 * down the MPI state that the previous process is still using.
	 */
	for (i = 0; xioctl(src->fd, VIDIOC_S_FMT, &fmt) < 0; i++) {
		if (errno != EBUSY || i == 50 || stop) {
			perror("VIDIOC_S_FMT");
			return -1;
		}
		usleep(100000);
	}
	if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG ||
	    fmt.fmt.pix.width != o->width || fmt.fmt.pix.height != o->height) {
		fprintf(stderr, "%s cannot capture MJPEG %ux%u\n", o->device, o->width, o->height);
		return -1;
	}
	/* Ask for more than we encode, so that each tick gets a fresh frame. */
	parm.parm.capture.timeperframe.numerator = 1;
	parm.parm.capture.timeperframe.denominator = o->vfr || o->fps > 30 ? o->fps : 30;
	if (xioctl(src->fd, VIDIOC_S_PARM, &parm) < 0)
		perror("VIDIOC_S_PARM");
	if (xioctl(src->fd, VIDIOC_REQBUFS, &req) < 0 || req.count > V4L2_BUFS) {
		perror("VIDIOC_REQBUFS");
		return -1;
	}
	for (i = 0; i < req.count; i++) {
		struct v4l2_buffer buf = {
			.index = i,
			.type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
			.memory = V4L2_MEMORY_MMAP,
		};

		if (xioctl(src->fd, VIDIOC_QUERYBUF, &buf) < 0) {
			perror("VIDIOC_QUERYBUF");
			return -1;
		}
		src->maps[i] = mmap(NULL, buf.length, PROT_READ, MAP_SHARED, src->fd, buf.m.offset);
		if (src->maps[i] == MAP_FAILED) {
			perror("mmap");
			return -1;
		}
		if (xioctl(src->fd, VIDIOC_QBUF, &buf) < 0) {
			perror("VIDIOC_QBUF");
			return -1;
		}
	}
	if (xioctl(src->fd, VIDIOC_STREAMON, &type) < 0) {
		perror("VIDIOC_STREAMON");
		return -1;
	}
	return 0;
}

static int file_open(struct source *src, const char *path)
{
	struct stat st;
	size_t i, cap = 64;
	FILE *f = fopen(path, "rb");

	if (!f || fstat(fileno(f), &st) < 0) {
		perror(path);
		return -1;
	}
	src->data = malloc(st.st_size);
	src->offsets = malloc(cap * sizeof(*src->offsets));
	if (!src->data || !src->offsets || fread(src->data, 1, st.st_size, f) != (size_t)st.st_size) {
		perror(path);
		return -1;
	}
	fclose(f);
	for (i = 0; i + 2 < (size_t)st.st_size; i++) {
		if (src->data[i] != 0xff || src->data[i + 1] != 0xd8 || src->data[i + 2] != 0xff)
			continue;
		if (src->count + 1 >= cap) {
			cap *= 2;
			src->offsets = realloc(src->offsets, cap * sizeof(*src->offsets));
			if (!src->offsets)
				return -1;
		}
		src->offsets[src->count++] = i;
	}
	src->offsets[src->count] = st.st_size;
	if (!src->count) {
		fprintf(stderr, "%s: no JPEG frames\n", path);
		return -1;
	}
	return 0;
}

static void source_release(struct source *src)
{
	if (!src->data && xioctl(src->fd, VIDIOC_QBUF, &src->cur) < 0)
		perror("VIDIOC_QBUF");
}

/* Returns the next JPEG frame, or NULL on an error or a signal. */
static unsigned char *source_next(struct source *src, unsigned int *len)
{
	if (src->data) {
		size_t tries;

		for (tries = 0; tries < src->count; tries++) {
			size_t i = src->next++ % src->count;
			unsigned char *p = src->data + src->offsets[i];

			*len = src->offsets[i + 1] - src->offsets[i];
			if (jpeg_complete(p, *len))
				return p;
			frames_bad++;
		}
		fprintf(stderr, "no complete JPEG frame\n");
		failed = 1;
		return NULL;
	}
	for (;;) {
		fd_set fds;
		struct timeval tv = { .tv_sec = 2 };

		FD_ZERO(&fds);
		FD_SET(src->fd, &fds);
		if (select(src->fd + 1, &fds, NULL, NULL, &tv) < 0) {
			if (errno == EINTR && !stop)
				continue;
			return NULL;
		}
		if (stop)
			return NULL;
		if (!FD_ISSET(src->fd, &fds)) {
			fprintf(stderr, "no frame from the camera for 2 s\n");
			continue;
		}
		memset(&src->cur, 0, sizeof(src->cur));
		src->cur.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		src->cur.memory = V4L2_MEMORY_MMAP;
		if (xioctl(src->fd, VIDIOC_DQBUF, &src->cur) < 0) {
			perror("VIDIOC_DQBUF");
			failed = 1;
			return NULL;
		}
		/* A frame that the camera did not send in full. */
		if ((src->cur.flags & V4L2_BUF_FLAG_ERROR) ||
		    !jpeg_complete(src->maps[src->cur.index], src->cur.bytesused)) {
			frames_bad++;
			source_release(src);
			continue;
		}
		*len = src->cur.bytesused;
		frames_cam++;
		return src->maps[src->cur.index];
	}
}

static int write_all(const unsigned char *p, size_t len)
{
	while (len) {
		ssize_t n = write(STDOUT_FILENO, p, len);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += n;
		len -= n;
	}
	return 0;
}

static void *capture_thread(void *arg)
{
	struct source *src = arg;

	while (!stop) {
		unsigned int len;
		unsigned char *p = source_next(src, &len);

		if (!p) {
			stop = 1;
			break;
		}
		pthread_mutex_lock(&latest.lock);
		if (len > latest.cap) {
			free(latest.buf);
			latest.cap = len * 2;
			latest.buf = malloc(latest.cap);
			if (!latest.buf) {
				perror("malloc");
				failed = stop = 1;
				pthread_mutex_unlock(&latest.lock);
				break;
			}
		}
		memcpy(latest.buf, p, len);
		latest.len = len;
		latest.seq++;
		latest.time = now();
		pthread_cond_signal(&latest.cond);
		pthread_mutex_unlock(&latest.lock);
		source_release(src);
	}
	pthread_cond_signal(&latest.cond);
	return NULL;
}

/*
 * Waits for the next tick and returns the newest frame with latest.lock held,
 * or NULL. *next is the time of the tick.
 */
static unsigned char *tick_next(const struct opts *o, double *next, unsigned int *len)
{
	static unsigned long seq;
	double period = 1.0 / o->fps;
	struct timespec ts;

	*next += period;
	ts.tv_sec = *next;
	ts.tv_nsec = (*next - ts.tv_sec) * 1e9;
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR && !stop)
		;
	/* Skip the ticks that we missed rather than catching up in a burst. */
	if (now() - *next > period)
		*next = now();
	pthread_mutex_lock(&latest.lock);
	if (stop || now() - latest.time > 5) {
		if (!stop) {
			fprintf(stderr, "no frame from the camera for 5 s\n");
			failed = 1;
		}
		pthread_mutex_unlock(&latest.lock);
		return NULL;
	}
	if (latest.seq == seq)
		frames_dup++;
	seq = latest.seq;
	*len = latest.len;
	return latest.buf;
}

static void *output_thread(void *arg)
{
	VENC_CHN_STATUS_S status;
	VENC_PACK_S *packs;

	(void)arg;
	/* u32CurPacks is the most packs a frame can have, not what is pending. */
	if (CVI_VENC_QueryStatus(VENC_CHN, &status) != CVI_SUCCESS ||
	    !(packs = calloc(status.u32CurPacks, sizeof(*packs)))) {
		fprintf(stderr, "cannot allocate stream packs\n");
		failed = stop = 1;
		return NULL;
	}
	while (!stop) {
		VENC_STREAM_S stream = { .pstPack = packs };
		unsigned int i;
		CVI_S32 ret;

		/* In bind mode VENC encodes the next frame only after ReleaseStream. */
		ret = CVI_VENC_GetStream(VENC_CHN, &stream, 500);
		if (ret != CVI_SUCCESS) {
			if (ret != CVI_ERR_VENC_BUSY)
				fprintf(stderr, "CVI_VENC_GetStream: %#x\n", ret);
			continue;
		}
		for (i = 0; i < stream.u32PackCount; i++) {
			VENC_PACK_S *p = &stream.pstPack[i];

			if (write_all(p->pu8Addr + p->u32Offset, p->u32Len - p->u32Offset) < 0) {
				if (errno != EPIPE) {
					perror("write");
					failed = 1;
				}
				stop = 1;
				break;
			}
			bytes_out += p->u32Len - p->u32Offset;
		}
		CVI_VENC_ReleaseStream(VENC_CHN, &stream);
		frames_out++;
	}
	free(packs);
	return NULL;
}

#define CHECK(call)                                                          \
	do {                                                                 \
		CVI_S32 ret_ = (call);                                       \
		if (ret_ != CVI_SUCCESS) {                                   \
			fprintf(stderr, "%s: %#x\n", #call, ret_);           \
			return -1;                                           \
		}                                                            \
	} while (0)

static int sys_init(const struct opts *o)
{
	VB_CONFIG_S vb = { .u32MaxPoolCnt = 2 };

	/* A process that died without cleaning up leaves the pools configured. */
	CVI_SYS_Exit();
	CVI_VB_Exit();

	vb.astCommPool[0].u32BlkSize = VDEC_GetPicBufferSize(PT_JPEG, o->width, o->height,
		PIXEL_FORMAT_YUV_PLANAR_422, DATA_BITWIDTH_8, COMPRESS_MODE_NONE);
	vb.astCommPool[0].u32BlkCnt = 3;
	vb.astCommPool[1].u32BlkSize = COMMON_GetPicBufferSize(o->out_width, o->out_height,
		PIXEL_FORMAT_NV12, DATA_BITWIDTH_8, COMPRESS_MODE_NONE, DEFAULT_ALIGN);
	vb.astCommPool[1].u32BlkCnt = 3;
	CHECK(CVI_VB_SetConfig(&vb));
	CHECK(CVI_VB_Init());
	CHECK(CVI_SYS_Init());
	return 0;
}

static int vdec_init(const struct opts *o)
{
	VDEC_CHN_ATTR_S attr = {
		.enType = PT_JPEG,
		.enMode = VIDEO_MODE_FRAME,
		.u32PicWidth = o->width,
		.u32PicHeight = o->height,
		.u32StreamBufSize = ALIGN(o->width * o->height, 0x4000),
		.u32FrameBufCnt = 3,
	};
	VDEC_CHN_PARAM_S param;

	attr.u32FrameBufSize = VDEC_GetPicBufferSize(PT_JPEG, o->width, o->height,
		PIXEL_FORMAT_YUV_PLANAR_422, DATA_BITWIDTH_8, COMPRESS_MODE_NONE);
	CHECK(CVI_VDEC_CreateChn(VDEC_CHN, &attr));
	CHECK(CVI_VDEC_GetChnParam(VDEC_CHN, &param));
	/* VDEC garbles the chroma when it converts 4:2:2 JPEG to NV12, VPSS does not. */
	param.enPixelFormat = PIXEL_FORMAT_YUV_PLANAR_422;
	CHECK(CVI_VDEC_SetChnParam(VDEC_CHN, &param));
	CHECK(CVI_VDEC_StartRecvStream(VDEC_CHN));
	return 0;
}

static int vpss_init(const struct opts *o)
{
	VPSS_GRP_ATTR_S grp = {
		.u32MaxW = o->width,
		.u32MaxH = o->height,
		.enPixelFormat = PIXEL_FORMAT_YUV_PLANAR_422,
		.stFrameRate = { -1, -1 },
	};
	VPSS_CHN_ATTR_S chn = {
		.u32Width = o->out_width,
		.u32Height = o->out_height,
		.enVideoFormat = VIDEO_FORMAT_LINEAR,
		.enPixelFormat = PIXEL_FORMAT_NV12,
		.stFrameRate = { -1, -1 },
		.bMirror = o->mirror,
		.bFlip = o->flip,
		.stAspectRatio.enMode = ASPECT_RATIO_NONE,
	};

	CHECK(CVI_VPSS_CreateGrp(VPSS_GRP, &grp));
	CHECK(CVI_VPSS_SetChnAttr(VPSS_GRP, VPSS_CHN_OUT, &chn));
	CHECK(CVI_VPSS_EnableChn(VPSS_GRP, VPSS_CHN_OUT));
	CHECK(CVI_VPSS_StartGrp(VPSS_GRP));
	return 0;
}

static int venc_init(const struct opts *o)
{
	VENC_CHN_ATTR_S attr = {
		.stVencAttr = {
			.enType = o->codec,
			.u32MaxPicWidth = o->out_width,
			.u32MaxPicHeight = o->out_height,
			.u32Profile = o->codec == PT_H264 ? CVI_H264_PROFILE_DEFAULT : 0,
			.bByFrame = CVI_TRUE,
			.u32PicWidth = o->out_width,
			.u32PicHeight = o->out_height,
		},
		.stGopAttr.enGopMode = VENC_GOPMODE_NORMALP,
	};
	int h264 = o->codec == PT_H264;

	switch (o->rc) {
	case RC_VBR: {
		VENC_H264_VBR_S *vbr = h264 ? &attr.stRcAttr.stH264Vbr : &attr.stRcAttr.stH265Vbr;

		attr.stRcAttr.enRcMode = h264 ? VENC_RC_MODE_H264VBR : VENC_RC_MODE_H265VBR;
		*vbr = (VENC_H264_VBR_S){ o->gop_sec * o->fps, 2, o->fps, o->fps, o->kbps, o->vfr };
		break;
	}
	case RC_CBR: {
		VENC_H264_CBR_S *cbr = h264 ? &attr.stRcAttr.stH264Cbr : &attr.stRcAttr.stH265Cbr;

		attr.stRcAttr.enRcMode = h264 ? VENC_RC_MODE_H264CBR : VENC_RC_MODE_H265CBR;
		*cbr = (VENC_H264_CBR_S){ o->gop_sec * o->fps, 2, o->fps, o->fps, o->kbps, o->vfr };
		break;
	}
	}
	CHECK(CVI_VENC_CreateChn(VENC_CHN, &attr));
	return 0;
}

/* VENC starts the thread that takes frames from VPSS only if it is already bound. */
static int venc_start(void)
{
	VENC_RECV_PIC_PARAM_S recv = { .s32RecvPicNum = -1 };

	CHECK(CVI_VENC_StartRecvFrame(VENC_CHN, &recv));
	return 0;
}

static int bind(MOD_ID_E src_mod, CVI_S32 src_dev, CVI_S32 src_chn,
		MOD_ID_E dst_mod, CVI_S32 dst_dev, CVI_S32 dst_chn, int on)
{
	MMF_CHN_S src = { .enModId = src_mod, .s32DevId = src_dev, .s32ChnId = src_chn };
	MMF_CHN_S dst = { .enModId = dst_mod, .s32DevId = dst_dev, .s32ChnId = dst_chn };

	if (on)
		CHECK(CVI_SYS_Bind(&src, &dst));
	else
		CHECK(CVI_SYS_UnBind(&src, &dst));
	return 0;
}

static void teardown(void)
{
	bind(CVI_ID_VPSS, VPSS_GRP, VPSS_CHN_OUT, CVI_ID_VENC, 0, VENC_CHN, 0);
	bind(CVI_ID_VDEC, 0, VDEC_CHN, CVI_ID_VPSS, VPSS_GRP, 0, 0);
	CVI_VENC_StopRecvFrame(VENC_CHN);
	CVI_VENC_ResetChn(VENC_CHN);
	CVI_VENC_DestroyChn(VENC_CHN);
	CVI_VPSS_StopGrp(VPSS_GRP);
	CVI_VPSS_DisableChn(VPSS_GRP, VPSS_CHN_OUT);
	CVI_VPSS_DestroyGrp(VPSS_GRP);
	CVI_VDEC_StopRecvStream(VDEC_CHN);
	CVI_VDEC_ResetChn(VDEC_CHN);
	CVI_VDEC_DestroyChn(VDEC_CHN);
	CVI_SYS_Exit();
	CVI_VB_Exit();
}

static int parse_size(const char *s, unsigned int *w, unsigned int *h)
{
	char extra;

	return sscanf(s, "%ux%u%c", w, h, &extra) == 2 ? 0 : -1;
}

static int parse_uint(const char *s, unsigned int min, unsigned int *v)
{
	unsigned long n;
	char *end;

	errno = 0;
	n = strtoul(s, &end, 10);
	if (errno || end == s || *end || *s == '-' || n < min || n > UINT_MAX)
		return -1;
	*v = n;
	return 0;
}

/* Waits for the first frame and checks it. */
static int first_frame_ok(struct source *src, int cfr)
{
	unsigned char *p;
	unsigned int len;
	int ok = 0;

	if (src->data)
		return jpeg_is_422(src->data + src->offsets[0], src->offsets[1] - src->offsets[0]);
	if (cfr) {
		pthread_mutex_lock(&latest.lock);
		while (!stop && !latest.seq)
			pthread_cond_wait(&latest.cond, &latest.lock);
		ok = latest.seq && jpeg_is_422(latest.buf, latest.len);
		pthread_mutex_unlock(&latest.lock);
		return ok;
	}
	p = source_next(src, &len);
	if (p) {
		ok = jpeg_is_422(p, len);
		source_release(src);
	}
	return ok;
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"Usage: %s [options] > stream\n"
		"       %s -l [-d DEVICE]\n"
		"  -d DEVICE  V4L2 camera (default /dev/video0)\n"
		"  -l         list the sizes and frame rates of every camera, or of DEVICE,\n"
		"             and mark those that uvcenc can encode\n"
		"  -i FILE    read concatenated JPEG frames from FILE as fast as possible\n"
		"  -s WxH     capture size (default 1920x1080)\n"
		"  -r FPS     output frame rate (default 15), or with -V the camera's\n"
		"  -V         variable frame rate: encode the camera frames as they come\n"
		"  -o WxH     encoded size (default: capture size)\n"
		"  -t XFORM   hflip, vflip or rot180\n"
		"  -c CODEC   h264 or h265 (default h264)\n"
		"  -m RC      rate control: vbr or cbr (default vbr)\n"
		"  -b KBPS    bit rate, the maximum for vbr (default 4000)\n"
		"  -g SECONDS keyframe interval (default 2)\n"
		"  -n FRAMES  stop after FRAMES frames\n"
		"  -v         print statistics to stderr every 5 s\n",
		argv0, argv0);
}

int main(int argc, char **argv)
{
	struct opts o = {
		.device = "/dev/video0",
		.width = 1920, .height = 1080, .fps = 15,
		.codec = PT_H264,
		.kbps = 4000, .gop_sec = 2,
	};
	struct source src = { .fd = -1 };
	struct sigaction sa = { .sa_handler = on_signal };
	pthread_t out, cap;
	double start = 0, last, last_idr, last_ok, tick;
	unsigned long last_cam = 0, last_in = 0, last_out = 0;
	int cfr, list = 0, device_set = 0, capturing = 0, outputting = 0, mpi = 0;
	int c, ret = 1;

	while ((c = getopt(argc, argv, "d:li:s:r:Vo:t:c:m:b:g:n:vh")) != -1) {
		switch (c) {
		case 'd':
			o.device = optarg;
			device_set = 1;
			break;
		case 'l': list = 1; break;
		case 'i': o.file = optarg; break;
		case 's':
			if (parse_size(optarg, &o.width, &o.height) < 0)
				goto bad;
			break;
		case 'r':
			if (parse_uint(optarg, 1, &o.fps) < 0)
				goto bad;
			break;
		case 'V': o.vfr = 1; break;
		case 'o':
			if (parse_size(optarg, &o.out_width, &o.out_height) < 0)
				goto bad;
			break;
		case 't':
			if (!strcmp(optarg, "hflip"))
				o.mirror = 1;
			else if (!strcmp(optarg, "vflip"))
				o.flip = 1;
			else if (!strcmp(optarg, "rot180"))
				o.mirror = o.flip = 1;
			else
				goto bad;
			break;
		case 'c':
			if (!strcmp(optarg, "h264"))
				o.codec = PT_H264;
			else if (!strcmp(optarg, "h265"))
				o.codec = PT_H265;
			else
				goto bad;
			break;
		case 'm':
			if (!strcmp(optarg, "vbr"))
				o.rc = RC_VBR;
			else if (!strcmp(optarg, "cbr"))
				o.rc = RC_CBR;
			else
				goto bad;
			break;
		case 'b':
			if (parse_uint(optarg, 1, &o.kbps) < 0)
				goto bad;
			break;
		case 'g':
			if (parse_uint(optarg, 1, &o.gop_sec) < 0)
				goto bad;
			break;
		case 'n':
			if (parse_uint(optarg, 1, &o.frames) < 0)
				goto bad;
			break;
		case 'v': o.verbose = 1; break;
		default:
bad:
			usage(argv[0]);
			return 2;
		}
	}
	if (optind < argc)
		goto bad;
	if (list) {
		glob_t g;
		size_t i;

		if (device_set) {
			list_formats(o.device);
		} else if (!glob("/dev/video*", 0, NULL, &g)) {
			for (i = 0; i < g.gl_pathc; i++)
				list_formats(g.gl_pathv[i]);
			globfree(&g);
		}
		printf("* uvcenc can encode it with -s WxH, if the camera sends 4:2:2 JPEG\n");
		return 0;
	}
	if (!o.out_width)
		o.out_width = o.width, o.out_height = o.height;
	if (!size_ok(o.width, o.height) || !size_ok(o.out_width, o.out_height)) {
		fprintf(stderr, "sizes from %ux%u to %ux%u only\n", VPSS_MIN_IMAGE_WIDTH,
			VPSS_MIN_IMAGE_HEIGHT, MAX_WIDTH, MAX_HEIGHT);
		return 2;
	}
	cfr = !o.file && !o.vfr;
	if (isatty(STDOUT_FILENO)) {
		usage(argv[0]);
		return 2;
	}

	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if ((o.file ? file_open(&src, o.file) : v4l2_open(&src, &o)) < 0)
		return 1;
	if (cfr) {
		if (pthread_create(&cap, NULL, capture_thread, &src)) {
			perror("pthread_create");
			return 1;
		}
		capturing = 1;
	}
	if (!first_frame_ok(&src, cfr)) {
		if (!stop)
			fprintf(stderr, "uvcenc takes only baseline 4:2:2 JPEG\n");
		goto out;
	}
	mpi = 1;
	if (sys_init(&o) < 0 || vdec_init(&o) < 0 || vpss_init(&o) < 0 || venc_init(&o) < 0 ||
	    bind(CVI_ID_VDEC, 0, VDEC_CHN, CVI_ID_VPSS, VPSS_GRP, 0, 1) < 0 ||
	    bind(CVI_ID_VPSS, VPSS_GRP, VPSS_CHN_OUT, CVI_ID_VENC, 0, VENC_CHN, 1) < 0 ||
	    venc_start() < 0)
		goto out;
	if (pthread_create(&out, NULL, output_thread, NULL)) {
		perror("pthread_create");
		goto out;
	}
	outputting = 1;

	start = last = last_idr = last_ok = tick = now();
	while (!stop && (!o.frames || frames_in < o.frames)) {
		VDEC_STREAM_S stream = { .bEndOfFrame = CVI_TRUE, .bDisplay = CVI_TRUE };
		double t;
		CVI_S32 r;

		stream.pu8Addr = cfr ? tick_next(&o, &tick, &stream.u32Len)
				     : source_next(&src, &stream.u32Len);
		if (!stream.pu8Addr)
			break;
		stream.u64PTS = (now() - start) * 1e6;
		do {
			r = CVI_VDEC_SendStream(VDEC_CHN, &stream, 1000);
		} while (r == CVI_ERR_VDEC_BUSY && !stop);
		if (cfr)
			pthread_mutex_unlock(&latest.lock);
		else
			source_release(&src);
		t = now();
		/* Skip a broken frame, but not a camera that sends only those. */
		if ((r == CVI_ERR_VDEC_ERR_SEND_FAILED || r == CVI_ERR_VDEC_ERR_GET_FAILED) &&
		    t - last_ok < 2) {
			frames_bad++;
			continue;
		}
		if (r != CVI_SUCCESS) {
			if (!stop) {
				fprintf(stderr, "CVI_VDEC_SendStream: %#x\n", r);
				failed = 1;
			}
			break;
		}
		frames_in++;
		last_ok = t;
		/*
		 * A dim scene slows the camera down, which would stretch a GOP
		 * counted in frames. Viewers that join late, and go2rtc, which
		 * swallows the first keyframe while probing, wait for the next.
		 */
		if (t - last_idr >= o.gop_sec) {
			CVI_VENC_RequestIDR(VENC_CHN, CVI_TRUE);
			last_idr = t;
		}
		if (o.verbose && t - last >= 5) {
			fprintf(stderr, "camera %.1f fps, in %.1f fps (%lu repeated, %lu broken), out %.1f fps, %.0f kbps\n",
				(frames_cam - last_cam) / (t - last), (frames_in - last_in) / (t - last),
				frames_dup, frames_bad, (frames_out - last_out) / (t - last),
				bytes_out * 8 / 1000.0 / (t - start));
			last = t, last_cam = frames_cam, last_in = frames_in, last_out = frames_out;
		}
	}
	/* Let the encoder drain what VDEC has already taken. */
	for (c = 0; c < 100 && !stop && frames_out < frames_in; c++)
		usleep(10000);
	ret = failed;
out:
	stop = 1;
	if (outputting)
		pthread_join(out, NULL);
	if (capturing)
		pthread_join(cap, NULL);
	if (outputting)
		fprintf(stderr, "%lu frames in (%lu repeated, %lu broken), %lu out in %.2f s: %.1f fps, %.0f kbps\n",
			frames_in, frames_dup, frames_bad, frames_out, now() - start,
			frames_out / (now() - start), bytes_out * 8 / 1000.0 / (now() - start));
	if (mpi)
		teardown();
	return ret;
}
