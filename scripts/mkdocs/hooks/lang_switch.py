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

"""Register the theme language switcher for the bilingual documentation site.

The Chinese and English sites are built separately by two Read the Docs
projects: the main project ``hixl`` (language ``zh-cn``) builds the Chinese
site and its translation project ``hixl-en`` (language ``en``) builds the
English site. Read the Docs serves both under the main project domain:

* Chinese: ``https://hixl.readthedocs.io/zh-cn/<version>/``
* English: ``https://hixl.readthedocs.io/en/<version>/``

This hook parses ``site_url`` (which on Read the Docs already carries the
``/<language>/<version>`` prefix) and exposes both entry URLs through the
mkdocs-material ``extra.alternate`` language selector.
"""

# (mkdocs-material locale, display name, Read the Docs URL language prefix)
SITE_LANGUAGES = (
    ("zh", "简体中文", "zh-cn"),
    ("en", "English", "en"),
)


def _split_site_url(url):
    """Split a Read the Docs URL into (domain, version), or return None."""
    parts = url.split("/")
    prefixes = {prefix for _, _, prefix in SITE_LANGUAGES}
    if len(parts) < 4 or parts[3] not in prefixes:
        return None
    version = parts[4] if len(parts) > 4 else "latest"
    return "/".join(parts[:3]), version


def on_config(config):
    base = str(config.get("site_url") or "").rstrip("/")
    if not base:
        return config

    split = _split_site_url(base)
    if split is None:
        return config

    domain, version = split
    config["extra"]["alternate"] = [
        {"name": name, "link": f"{domain}/{prefix}/{version}/", "lang": locale}
        for locale, name, prefix in SITE_LANGUAGES
    ]
    return config
