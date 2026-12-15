#!/usr/bin/env python3
"""Write the variables a devshell sets or changes to $GITHUB_ENV, and its PATH to $GITHUB_PATH.

Usage: export_env.py ENV_BEFORE ENV_AFTER, each the output of `env -0`.
"""

import os
import sys

# Variables that belong to the step or the runner, not to the shell's toolchain.
SKIP = {"_", "PWD", "OLDPWD", "SHLVL", "HOME", "TMPDIR", "TEMP", "TMP", "TERM", "SHELL", "PATH"}
SKIP_PREFIXES = ("GITHUB_", "RUNNER_", "ACTIONS_", "NIX_BUILD_TOP", "NIX_LOG_FD")


def read(path):
    with open(path, "rb") as f:
        items = f.read().split(b"\0")
    env = {}
    for item in items:
        if b"=" in item:
            key, _, value = item.partition(b"=")
            env[key.decode()] = value.decode(errors="replace")
    return env


before, after = read(sys.argv[1]), read(sys.argv[2])
count = 0
with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as out:
    for key, value in sorted(after.items()):
        if key in SKIP or key.startswith(SKIP_PREFIXES) or before.get(key) == value:
            continue
        delimiter = "NIX_SETUP_EOF"
        while delimiter in value:
            delimiter += "_"
        out.write(f"{key}<<{delimiter}\n{value}\n{delimiter}\n")
        count += 1

# GITHUB_PATH prepends, so write the shell's PATH entries last to first to keep their order.
added = [p for p in after.get("PATH", "").split(":") if p and p not in before.get("PATH", "").split(":")]
with open(os.environ["GITHUB_PATH"], "a", encoding="utf-8") as out:
    for entry in reversed(added):
        out.write(entry + "\n")
print(f"exported {count} variables and {len(added)} PATH entries")
