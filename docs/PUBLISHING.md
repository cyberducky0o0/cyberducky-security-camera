# Publishing the public source

Publish the source archive made by the command below. The development folder can contain
working credentials even when Git ignores them. A ZIP made by Finder includes ignored files.

## Prepare the archive

Install Python 3.9+ and [Gitleaks](https://github.com/gitleaks/gitleaks#installing). On macOS
with Homebrew, `brew install gitleaks` installs the scanner. The release checks were exercised
with Gitleaks 8.30.1.

From the project root:

```sh
python3 tools/check_public.py --export
```

This reads only the explicit list in `tools/public_files.txt`, checks the bytes for private
paths, populated device credentials, local network identifiers and image metadata, and runs
Gitleaks on that same snapshot. If local `sdkconfig` files exist, it also checks for their
credential values in the public files. The resulting archive is
`dist/cyberducky-vision-public.zip`. It has no Git history or author email metadata.

The archive excludes `sdkconfig`, backups, editor settings, assistant skills, downloaded
components, binaries, build logs and packet captures. The credential defaults are empty.
The project name and MIT copyright attribution remain intentionally public.

To add a new public file, review its contents and add its relative path to
`tools/public_files.txt`. Private paths remain prohibited even if added to that list.
Review screenshots visually; a text scanner cannot reliably detect credentials drawn into pixels.

## Start a fresh repository

Extract the archive into a new directory and run these commands there, before entering any
device credentials:

```sh
git init -b main
chmod +x .githooks/pre-commit
git config core.hooksPath .githooks
git add .
python3 tools/check_public.py --staged
git diff --cached --stat
```

The hook scans the complete index, including previously tracked files and force-added ignored
files. It reads the staged blobs, so cleaning a working file after staging a secret cannot hide it.
Gitleaks must be installed or the check fails closed.

Before the first commit, set a public author name and your **GitHub-provided noreply email**
using repository-local `git config user.name` and `git config user.email`. Copy the noreply
address from your GitHub email settings; do not guess it. Otherwise Git may use a personal
email from your global configuration. No author identity is preconfigured in this release.

```sh
git commit -m "Initial public source release"
gitleaks git --redact --no-banner --ignore-gitleaks-allow --log-opts="--all"
```

Create an empty GitHub repository, set it as `origin`, then push `main` after the checks pass.
Enable GitHub secret scanning and push protection where available. The included Actions workflow
checks the tracked snapshot, scans fetched history, and runs the host tests. CI runs after upload,
so it cannot prevent the initial exposure of a secret; run the local hook before committing.

Git hooks are local settings and are not enabled automatically when someone clones the repository.
Repeat `git config core.hooksPath .githooks` in each clone. Hooks can be bypassed and scanners
cannot detect every secret. Review the staged diff locally before each commit; never force-add
private files or publish configured firmware binaries as release assets.

## Existing repositories and exposed credentials

This release was prepared from a folder without a `.git` directory. No previous remote repository,
fork, cached commit, release asset or other clone was audited. A clean source archive does not
clean an existing repository's history. Keep the first publication separate from any old history
until that history has been inspected.

If credentials were exposed in build output, a screenshot, a chat or a commit, rotate them at
their source. Deleting a file or adding `.gitignore` does not revoke a password or webhook.
Update the local configuration afterward and rebuild. GitHub documents
[removing sensitive data and rotating exposed secrets](https://docs.github.com/en/authentication/keeping-your-account-and-data-secure/removing-sensitive-data-from-a-repository).

## Sharing diagnostics

ESP-IDF build tools can print configured Kconfig values. Serial logs can include the Wi-Fi name,
MAC addresses and device IP. Share only reviewed, redacted excerpts. Do not upload `build/`,
`sdkconfig`, flash dumps, configured `.bin`/`.elf` files or unreviewed packet captures.

## Checks you can repeat

```sh
python3 -m unittest discover -s tools/tests -v
python3 tools/check_public.py
cc -Wall -Wextra -Werror -Icomponents/live_stream components/live_stream/live_auth.c \
  components/live_stream/test_host/live_auth_test.c -o /tmp/live_auth_test
/tmp/live_auth_test
```

These checks cover publication hygiene and authentication helpers. Hardware operation, Wi-Fi
stability and a full security assessment remain separate work; see [Workflows](WORKFLOWS.md).
