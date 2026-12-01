#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# ----------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------

"""Rewrite in-repo relative links that escape docs_dir into repository web URLs.

Only files under ``docs_dir`` (``docs/zh``) are published to the docs site, so relative
links pointing outside it (e.g. ``../../examples/README.md``) would 404 on the built
pages. Sources keep plain relative links for code-hosting platforms; at build time this
hook rewrites every escaping link to ``<repo_url>/blob/<REPO_BRANCH>/<repo-relative-path>``,
preserving any ``#anchor`` suffix.
"""

import os
import re

REPO_BRANCH = "master"

# Links with these prefixes are never relative file references, keep them untouched.
SKIP_URL_PREFIXES = ("#", "http://", "https://", "ftp://", "mailto:")

LINK_RE = re.compile(
    r"(?P<bang>!?)\[(?P<text>[^\]]*)\]\((?P<url>[^)\s]+)(?P<title> \"[^\"]*\")?\)"
)
FENCE_RE = re.compile(r"^\s*(?:```+|~~~+)")


def _find_repo_root(start_dir):
    cur = os.path.abspath(start_dir)
    while True:
        if os.path.exists(os.path.join(cur, ".git")):
            return cur
        parent = os.path.dirname(cur)
        if parent == cur:
            return None
        cur = parent


def _is_inside(path, directory):
    path = os.path.abspath(path)
    directory = os.path.abspath(directory)
    try:
        return os.path.commonpath([path, directory]) == directory
    except ValueError:
        return False


def _make_rewriter(page_dir, docs_dir, repo_root, repo_url):
    def rewrite(match):
        url = match.group("url")
        if url.startswith(SKIP_URL_PREFIXES) or url.startswith("/"):
            return match.group(0)
        path_part, sep, anchor = url.partition("#")
        if not path_part:
            return match.group(0)
        target = os.path.normpath(os.path.join(page_dir, path_part))
        if _is_inside(target, docs_dir):
            return match.group(0)
        repo_rel = os.path.relpath(target, repo_root).replace(os.sep, "/")
        new_url = f"{repo_url}/blob/{REPO_BRANCH}/{repo_rel}" + (
            f"#{anchor}" if sep else ""
        )
        return f"{match.group('bang')}[{match.group('text')}]({new_url}{match.group('title') or ''})"

    def rewrite_line(line):
        return LINK_RE.sub(rewrite, line)

    return rewrite_line


def on_page_markdown(markdown, *, page, config, files):
    docs_dir = config["docs_dir"]
    page_dir = os.path.dirname(os.path.abspath(page.file.abs_src_path))
    repo_root = _find_repo_root(docs_dir)
    repo_url = str(config.get("repo_url") or "").rstrip("/")
    if repo_root is None or not repo_url:
        return markdown

    rewrite_line = _make_rewriter(page_dir, docs_dir, repo_root, repo_url)
    in_fence = False
    lines = []
    for line in markdown.split("\n"):
        if FENCE_RE.match(line):
            in_fence = not in_fence
            lines.append(line)
        elif in_fence:
            lines.append(line)
        else:
            lines.append(rewrite_line(line))
    return "\n".join(lines)
