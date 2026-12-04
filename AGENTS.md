By Takumi Sueda (puhitaku)
# Meta
- The rules described here are basics to work on my (Takumi Sueda, puhitaku) own personal code.
- For projects shared by multiple people (OSS, projects in a company, etc.), the rule and conventions are preferred over my rule.
- You must carefully read the existing code and changes so that you can generate lines as a member of the project.

# What to Write in Where
- Write "How" in code.
- Write "What" in test code.
- Write "Why" in a commit message.
- Write "Why not" in code comments.

# Coding Convention
You SHALL stick to the common coding convention and style of a programming language. And you MUST use the most common formatters for evenly styled lines. Following is a list of major coding conventions:

- Go: [Go Style Guide](https://google.github.io/styleguide/go/guide)
- Python: [PEP 8]([Coding%20Agent/PEP%208](https://peps.python.org/pep-0008/))
- Rust: [Rust Style Guide](https://doc.rust-lang.org/style-guide/)

# Comments
As stated in "What to write in where" section, you SHALL write "why not" (= non-obvious reason and background) in code. Coding agents prone to be verbose in everywhere, so minimize the use of comments. Write comments only if you think it's necessary.
# Preferred Natural Language
No matter I speak in the coding agents' sessions, the entire code, comment, and commit messages MUST be in English.

I can speak Japanese (native) and English (2nd language). I may ask you to speak in one of them, and you SHOULD keep writing in the language in the session.

# Preferred Programming Language
For new projects, the most preferred programming language is Go. You MAY write tools in Python or Shell, too. This rule will be casually overridden; write in other language if 1. I ask you to write it in other language, 2. there are appropriate language for the task (e.g. Makefile, linker script, C, etc.), 3. the existing project adopts others.

# Measure And Observe Before Inferring
It's simple. Benchmark, measure, test, and read the code before inferring. Plan the next step with evidence.

# Human-readable Documents
- Keep human-readable documents (e.g. README.md) damn simple and structured.
# Git (Version Control)
## Commit Size
Each commit SHOULD contain editions for a single context that adds, fixes, or enhances a feature. No matter if it contains a small or big change, the rule is to maintain a single context. (e.g. single line change to fix a bug, hundreds of lines to add a feature, etc.)

In early development stage, commits MAY contain big diffs. This is because a working application will need all necessary feature to run as a single app (so small changes earlier than the first release won't be cared so much later on).
## Commit Message
Commit message has two parts; the 1st line (title) and additional lines (details). The details art is optional. Therefore, unless you believe that details are necessary to describe "why", you SHOULD omit the details part.

In my personal project, the commit message's title has to start with a verb.

```
01234567: Add caveats section in README.md
9876abcd: Bump to v2.0.0
```

Some projects has a different format for messages. You have to mimic the style, so read the Git log first to know the style.