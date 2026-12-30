#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build unsigned ARM64 bundles. Never installs, signs or enables an extension."""
import argparse
from pathlib import Path
import plistlib
import re
import subprocess

here = Path(__file__).resolve().parent
host_id = "org.liuqin.camera"
extension_id = host_id + ".extension"
host_name = "LiuqinCamera"
extension_name = "LiuqinCameraExtension"

def metadata(root, group):
    app = root / (host_name + ".app") / "Contents"
    ext = app / "Library/SystemExtensions" / (extension_id + ".systemextension") / "Contents"
    for bundle, identifier, name, kind in [(app,host_id,host_name,"APPL"), (ext,extension_id,extension_name,"SYSX")]:
        (bundle / "MacOS").mkdir(parents=True, exist_ok=True)
        info = dict(CFBundleIdentifier=identifier, CFBundleExecutable=name, CFBundlePackageType=kind,
                    CFBundleDisplayName="小米平板摄像头", CFBundleName=name,
                    CFBundleShortVersionString="0.7", CFBundleVersion="7", LSMinimumSystemVersion="14.0",
                    CFBundleSupportedPlatforms=["MacOSX"], CFBundleDevelopmentRegion="zh_CN",
                    NSSystemExtensionUsageDescription="在视频通话中使用平板的前置或后置摄像头。")
        ent = {"com.apple.security.app-sandbox": True, "com.apple.security.application-groups": [group]}
        if bundle == ext:
            info["CMIOExtension"] = {"CMIOExtensionMachServiceName": group}
            ent["com.apple.security.temporary-exception.iokit-user-client-class"] = ["LiuqinCameraClient"]
        else:
            ent["com.apple.developer.system-extension.install"] = True
        (bundle / "Info.plist").write_bytes(plistlib.dumps(info))
        (root / (name + ".entitlements")).write_bytes(plistlib.dumps(ent))
    return app / "MacOS" / host_name, ext / "MacOS" / extension_name

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("destination", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--mach-service", help="Approved TeamIdentifierPrefix + app group")
    mode.add_argument("--binaries-only", action="store_true", help="Compile without generating a team or entitlements")
    parser.add_argument("--metadata-only", action="store_true", help="Check the bundle layout without compiling")
    args = parser.parse_args()
    if args.binaries_only and args.metadata_only:
        parser.error("metadata requires an approved app group")
    if not args.binaries_only and (len(args.mach_service)>255 or not re.fullmatch(r"[A-Z0-9]{10}(?:\.[A-Za-z0-9][A-Za-z0-9-]*)+", args.mach_service)):
        parser.error("expected an approved team-prefixed app group")
    out = args.destination.resolve()
    if out.exists() and (not out.is_dir() or any(out.iterdir())):
        parser.error("use a new or empty output directory")
    if args.binaries_only:
        out.mkdir(parents=True, exist_ok=True)
        app, binary = out / host_name, out / extension_name
    else:
        app, binary = metadata(out, args.mach_service)
    if args.metadata_only:
        print("Metadata only, no executables:", out)
        return
    inc = here.parents[1] / "package"
    sdk = subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-path"], text=True).strip()
    common = ["-arch", "arm64", "-isysroot", sdk, "-mmacosx-version-min=14.0", "-O2", "-I", inc, "-Wall"]
    subprocess.run(["xcrun", "clang", *common, "-fobjc-arc", "-fblocks", "-c", here / (extension_name + ".m"),
                    "-o", out / "Provider.o"], check=True)
    subprocess.run(["xcrun", "clang++", *common, "-std=c++17", "-fno-rtti", "-fno-exceptions", "-c",
                    here / "Convert.cpp", "-o", out / "Convert.o"], check=True)
    libs = ["Foundation", "CoreFoundation", "CoreMediaIO", "CoreMedia", "CoreVideo", "IOKit", "AVFoundation"]
    frameworks = [word for lib in libs for word in ("-framework", lib)]
    subprocess.run(["xcrun", "clang++", *common, out / "Provider.o", out / "Convert.o",
                    *frameworks, "-o", binary], check=True)
    subprocess.run(["xcrun", "swiftc", "-sdk", sdk, "-target", "arm64-apple-macosx14.0", "-swift-version", "5",
                    "-O", "-framework", "SystemExtensions", "-framework", "IOKit", "-framework", "AppKit",
                    "-framework", "AVFoundation",
                    here / "Host.swift", "-o", app], check=True)
    for exe in (app, binary):
        subprocess.run(["xcrun", "lipo", exe, "-verify_arch", "arm64"], check=True)
    print("Unsigned build:", out if args.binaries_only else app.parents[2])

if __name__ == "__main__":
    main()
