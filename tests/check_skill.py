#!/usr/bin/env python3
"""Checks the skills in templates/skills/ against the Agent Skills specification
(https://agentskills.io/specification) and against Sonde (design 0088): the frontmatter's
name and description, the body's length, the files the body names, and that
metadata.sonde-version is the version in CMakeLists.txt. Also that the Claude Code plugin
in plugins/sonde/ holds the same skill and has the same version.

    python3 tests/check_skill.py            # check
    python3 tests/check_skill.py --update   # copy the skills into the plugin first

Run by tools/check.py, beside tests/check_coverage.py. No third-party modules: the
frontmatter is read as the flat "key: value" lines and one-level "metadata:" map that
Sonde's skills use, and anything else in it is refused.
"""

import json
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKILLS = os.path.join(ROOT, "templates", "skills")
PLUGIN = os.path.join(ROOT, "plugins", "sonde")
NAME = re.compile(r"^[a-z0-9]+(-[a-z0-9]+)*$")
KNOWN = {"name", "description", "license", "compatibility", "metadata", "allowed-tools"}


def frontmatter(text):
    """The frontmatter as a dict (metadata as a dict too), and the body; raises ValueError."""
    if not text.startswith("---\n"):
        raise ValueError("doesn't start with a '---' line")
    end = text.find("\n---\n", 4)
    if end < 0:
        raise ValueError("its frontmatter has no closing '---' line")
    fields, current = {}, None
    for line in text[4:end].splitlines():
        if line.startswith("  ") and current == "metadata":
            key, _, value = line.strip().partition(":")
            fields["metadata"][key.strip()] = value.strip().strip('"')
            continue
        key, sep, value = line.partition(":")
        if not sep or line.startswith(" "):
            raise ValueError(f"frontmatter line isn't 'key: value': {line!r}")
        current = key.strip()
        fields[current] = {} if current == "metadata" and not value.strip() else value.strip()
    return fields, text[end + 5:]


def project_version():
    with open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8") as f:
        match = re.search(r"project\(Sonde\s+VERSION\s+([0-9.]+)", f.read())
    return match.group(1) if match else None


def check(directory):
    """The problems with the skill in @p directory."""
    problems = []
    name = os.path.basename(directory)
    path = os.path.join(directory, "SKILL.md")
    if not os.path.isfile(path):
        return [f"{name}: no SKILL.md"]
    with open(path, encoding="utf-8") as f:
        text = f.read()
    try:
        fields, body = frontmatter(text)
    except ValueError as e:
        return [f"{name}/SKILL.md {e}"]
    for key in sorted(set(fields) - KNOWN):
        problems.append(f"{name}: '{key}' isn't a field of the Agent Skills specification")
    skill_name = fields.get("name", "")
    if not (1 <= len(skill_name) <= 64 and NAME.match(skill_name)):
        problems.append(f"{name}: name {skill_name!r} must be 1-64 of a-z, 0-9 and single "
                        "hyphens, not at either end")
    if skill_name != name:
        problems.append(f"{name}: name {skill_name!r} must match its directory")
    description = fields.get("description", "")
    if not 1 <= len(description) <= 1024:
        problems.append(f"{name}: the description is {len(description)} characters; 1-1024")
    if "compatibility" in fields and not 1 <= len(fields["compatibility"]) <= 500:
        problems.append(f"{name}: compatibility must be 1-500 characters")
    lines = body.count("\n")
    if lines >= 500:
        problems.append(f"{name}: the body is {lines} lines; the specification asks for under 500")
    version = fields.get("metadata", {}).get("sonde-version") if isinstance(
        fields.get("metadata"), dict) else None
    if version != project_version():
        problems.append(f"{name}: metadata.sonde-version is {version!r}, CMakeLists.txt says "
                        f"{project_version()!r}")
    # Files the body names by a relative path, such as references/layout.md.
    for ref in re.findall(r"\]\(((?:references|scripts|assets)/[^)\s]+)\)", body):
        if not os.path.isfile(os.path.join(directory, ref)):
            problems.append(f"{name}: the body names {ref}, which isn't there")
    return problems


def files_under(directory):
    """Every file under @p directory, by its path relative to it."""
    found = set()
    for base, _, names in os.walk(directory):
        found.update(os.path.relpath(os.path.join(base, n), directory) for n in names)
    return found


def check_plugin(update):
    """The problems with the plugin: its skills must be the templates' skills, byte for
    byte, and its version the project's. With @p update, its skills are copied first."""
    plugin_skills = os.path.join(PLUGIN, "skills")
    if update:
        shutil.rmtree(plugin_skills, ignore_errors=True)
        shutil.copytree(SKILLS, plugin_skills)
    problems = []
    for rel in sorted(files_under(SKILLS) | files_under(plugin_skills)):
        a, b = os.path.join(SKILLS, rel), os.path.join(plugin_skills, rel)
        if not (os.path.isfile(a) and os.path.isfile(b)):
            problems.append(f"plugins/sonde/skills/{rel} and templates/skills/{rel}: only one "
                            "exists (run tests/check_skill.py --update)")
            continue
        with open(a, "rb") as fa, open(b, "rb") as fb:
            if fa.read() != fb.read():
                problems.append(f"plugins/sonde/skills/{rel} differs from templates/skills/{rel} "
                                "(run tests/check_skill.py --update)")
    with open(os.path.join(PLUGIN, ".claude-plugin", "plugin.json"), encoding="utf-8") as f:
        version = json.load(f).get("version")
    if version != project_version():
        problems.append(f"plugins/sonde/.claude-plugin/plugin.json: version is {version!r}, "
                        f"CMakeLists.txt says {project_version()!r}")
    return problems


def main():
    if not os.path.isdir(SKILLS):
        return 0
    problems = []
    for entry in sorted(os.listdir(SKILLS)):
        if os.path.isdir(os.path.join(SKILLS, entry)):
            problems += check(os.path.join(SKILLS, entry))
    problems += check_plugin("--update" in sys.argv[1:])
    for p in problems:
        print(f"    FAIL {p}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
