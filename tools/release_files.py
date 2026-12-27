"""Which of the repository's files ship in the open-source release: every file git tracks, except the private
folder, the assistant's own files and the mutation checks. tests/test_release_names.py checks these files, and
tools/export_release.py copies them into the public repository's folder."""

import os
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Folders and files that stay in the private repository.
PRIVATE_DIRS = ("private/", "docs/", ".claude/", "build/", ".git/")
PRIVATE_FILES = {"CLAUDE.md", ".mcp.json", "tools/mutation_checks.py"}


def tracked_files(root=ROOT):
    """Every file git tracks (paths with forward slashes), or every file under `root` when git can't be run."""
    try:
        out = subprocess.run(["git", "ls-files"], cwd=root, capture_output=True, text=True, check=True).stdout
        return [f for f in out.splitlines() if f]
    except (OSError, subprocess.CalledProcessError):
        files = []
        for base, dirs, names in os.walk(root):
            dirs[:] = [d for d in dirs if d not in (".git", "build", "__pycache__", ".claude", "private")]
            for n in names:
                files.append(os.path.relpath(os.path.join(base, n), root).replace("\\", "/"))
        return files


def new_files(root=ROOT):
    """Files not yet in git that would ship once committed."""
    try:
        out = subprocess.run(["git", "ls-files", "--others", "--exclude-standard"], cwd=root, capture_output=True,
                             text=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return []
    return [f for f in out.splitlines() if f and is_shipped(f) and os.path.isfile(os.path.join(root, f))]


def is_shipped(rel):
    return rel not in PRIVATE_FILES and not rel.startswith(PRIVATE_DIRS)


def shipped_files(root=ROOT):
    return [f for f in tracked_files(root) if is_shipped(f) and os.path.isfile(os.path.join(root, f))]
