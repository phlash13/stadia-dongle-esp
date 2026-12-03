#!/usr/bin/env python3
"""Apply an ESP-IDF 6 compatibility fix to espp/sdcard 1.5.0.

The upstream component currently calls the deprecated two-argument
esp_vfs_fat_register() overload on IDF 6.0. That overload takes four
arguments; the configuration-structure API is esp_vfs_fat_register_cfg().
"""
from pathlib import Path

source = Path("managed_components/espp__sdcard/src/sdcard.cpp")
if not source.is_file():
    raise SystemExit(f"Expected managed component source not found: {source}")

text = source.read_text()
old = "err = esp_vfs_fat_register(&conf, &fs);"
new = "err = esp_vfs_fat_register_cfg(&conf, &fs);"

# Check for the broken call first: upstream may already contain the new API
# in another preprocessor branch, which must not mask this IDF 6 call.
old_count = text.count(old)
if old_count:
    if old_count != 1:
        raise SystemExit(
            f"Unexpected espp/sdcard source: found {old_count} legacy two-argument calls"
        )
    text = text.replace(old, new, 1)
    source.write_text(text)
    print("Patched espp/sdcard VFS registration for ESP-IDF 6")
elif new in text:
    print("espp/sdcard already has the ESP-IDF 6 VFS compatibility fix")
else:
    raise SystemExit(
        "Unexpected espp/sdcard source: refusing to apply an unverified patch"
    )

if old in source.read_text():
    raise SystemExit("Patch verification failed: legacy two-argument call remains")
