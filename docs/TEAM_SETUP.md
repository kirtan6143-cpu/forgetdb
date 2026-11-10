# Team setup: from a fresh Windows laptop to a passing check

For Friend A and Friend B. Do this once, in order. It takes about 30 to 45
minutes, most of it downloads. After this, open `docs/PHASES.md`.

Every command below goes into the Ubuntu (WSL) terminal unless it says
PowerShell. Lines starting with `#` are comments; do not type them.

---

## 1. Install WSL2 and Ubuntu (skip if `wsl -l -v` already shows VERSION 2)

In **PowerShell, run as administrator**:

```powershell
wsl --install -d Ubuntu
```

Restart Windows when it asks. Ubuntu opens and asks for a new Linux user
name and password (this password is for `sudo`; it can differ from Windows).

Check it is WSL **2**, in PowerShell:

```powershell
wsl -l -v
```

If VERSION says 1: `wsl --set-version Ubuntu 2`. On WSL1 the leak checker
cannot run (the check table shows a SKIP row), so use WSL2.

## 2. Install the tools (Ubuntu terminal)

```sh
sudo apt update
sudo apt install -y build-essential git unzip valgrind perl
cc --version          # note this line for your report
```

## 3. Get the project into the Linux file system

Two ways. Use **A** if Kirtan has put the project on GitHub (the normal case
once work starts); use **B** for the zip.

**A. From the shared Git repository**

```sh
cd ~
git clone <the repository URL Kirtan sends you> forgetdb
cd forgetdb
```

**B. From the zip** (it was saved by Windows into Downloads):

```sh
cd ~
cp /mnt/c/Users/<your Windows user name>/Downloads/forgetdb-part1-v7.zip ~/
unzip forgetdb-part1-v7.zip
cd forgetdb
```

Work in `~/forgetdb`, **never under `/mnt/c/...`**: the Windows drive
handles symbolic links, hard links and permissions differently, and the
safety tests create them on purpose. If you edit files with a Windows editor,
use VS Code with the "WSL" extension (it edits inside Linux); editing through
`/mnt/c` can add Windows line endings, which the Makefile detects and names.

## 4. Tell Git who you are (once per laptop)

```sh
git config --global user.name  "Your Name"
git config --global user.email "you@example.com"
git config --global core.autocrlf false
```

## 5. Run the Part 1 check

```sh
make verify-p1
```

Expected: every row PASS and the last line `RESULT: PASS (verify p1)`,
in about a minute or two. Compare with `results/p1_verify.txt` (Kirtan's run).
Then:

```sh
build/rel/bin/fdb trace      # a 5-node graph built step by step, a search, a soft delete
build/rel/bin/fdb selftest
make verify-a                # FAILS today: Friend A's tests do not exist yet. Expected.
make verify-b                # FAILS today for the same reason. Expected.
```

If `make verify-p1` fails on your machine: **stop**. Check
`docs/HANDOFF.md` section 9 (troubleshooting), then send Kirtan the table
and `build/verify/p1.log`. Do not build on a failing base.

## 6. Your own branch

```sh
git switch -c friend-a       # Friend B: friend-b
git push -u origin friend-a  # only with the shared repository (way A)
```

Merge into `main` at least weekly, and only when `make verify-p1` and
`make test` pass (ARCHITECTURE section 11).

## 7. Using Claude (or another AI assistant) on this project

The course allows it (confirmed by Kirtan). Two ways:

- **Claude Code in your Ubuntu terminal** (it can read the files and run the
  checks itself): install it from Anthropic's instructions at
  https://docs.claude.com, then start it inside `~/forgetdb`.
- **The Claude app** (web, desktop or phone): attach the project zip, or the
  files your stop needs, to the chat.

Either way, start every new chat by pasting the **project prompt** in
`docs/PHASES.md` section 2, then the **stop prompt** for the stop you are on.
The assistant must stop at the end of each stop and wait for you.

Before you accept any change, read it. In the viva you must explain every
line you submit (ARCHITECTURE section 11).

## 8. Kirtan: putting the project on GitHub (once)

On a machine with the project (the zip already contains the Git history and
the tag `part1-complete`):

```sh
# create an EMPTY private repository on github.com first (no README), then:
cd ~/forgetdb
git remote add origin https://github.com/<your user name>/forgetdb.git
git push -u origin main
git push origin --tags
```

On github.com: Settings, Collaborators, add Friend A and Friend B. Send them
the repository URL. The repository holds only synthetic data; never commit
real personal data, passwords or keys.
