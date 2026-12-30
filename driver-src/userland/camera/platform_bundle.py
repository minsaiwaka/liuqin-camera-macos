#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026 yzddMr6 and contributors. All rights reserved.
# Launch layout adapted from onepluspad-2pro-macos/userland/camera-extension.
"""Prepare an offline component for the liuqin OS integrator. No install or trust changes."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import tempfile

IDENT = "org.liuqin.camera.extension"
EXE = "LiuqinCameraExtension"
BUNDLE = Path("usr/local/libexec") / (EXE + ".systemextension")
MACH = BUNDLE / "Contents/MacOS" / EXE
JOB = Path("Library/LaunchDaemons") / (IDENT + ".plist")
ENT = {"com.apple.security.app-sandbox": True,
       "com.apple.security.temporary-exception.iokit-user-client-class": ["LiuqinCameraClient"]}
INFO = dict(CFBundleIdentifier=IDENT, CFBundleExecutable=EXE, CFBundlePackageType="SYSX",
            CFBundleShortVersionString="0.7", CFBundleVersion="7",
            CFBundleDisplayName="小米平板摄像头", CFBundleName=EXE,
            CFBundleSupportedPlatforms=["MacOSX"], CFBundleDevelopmentRegion="zh_CN",
            CFBundleInfoDictionaryVersion="6.0", LSMinimumSystemVersion="14.0",
            NSSystemExtensionUsageDescription="在视频通话中使用平板的前置或后置摄像头。",
            CMIOExtension={"CMIOExtensionMachServiceName": IDENT})
LABEL = "_cmiodalassistants"
LAUNCH = dict(Label=IDENT, UserName=LABEL, GroupName=LABEL, EnablePressuredExit=True,
              POSIXSpawnType="Interactive", ProgramArguments=["/" + MACH.as_posix()],
              MachServices={IDENT: True},
              LaunchEvents={"com.apple.cmio.registerassistantservice.system-extensions.matching":
                            {IDENT: {"CMIOExtensionBundleIdentifier": IDENT}}})


def check(ok, what):
    if not ok:
        raise ValueError(what)


def signature_slots(root):
    """Read Mach-O slots directly; codesign display output varies by macOS version."""
    b = (root / MACH).read_bytes()
    magic, cpu, sub, kind, n, size = struct.unpack_from("<6I", b)
    check((magic, cpu, sub & 0xffffff, kind) == (0xfeedfacf, 0x100000c, 0, 2), "ARM64 executable")
    check(0 < n <= size // 8 and 32 + size < len(b), "load commands")
    pos, sig = 32, None
    for _ in range(n):
        cmd, length = struct.unpack_from("<II", b, pos)
        check(length >= 8 and length % 8 == 0 and pos + length <= size + 32, "load command")
        if cmd == 0x1d:
            check(sig is None and length == 16, "unique code signature")
            sig = struct.unpack_from("<II", b, pos + 8)
        pos += length
    check(pos == size + 32 and sig and sig[0] >= pos and sum(sig) == len(b), "signature range")
    block = b[sig[0]:]
    magic, total, count = struct.unpack_from(">3I", block)
    check(magic == 0xfade0cc0 and 12 + 8 * count <= total <= len(block), "signature header")
    blobs = {}
    for i in range(count):
        slot, p = struct.unpack_from(">II", block, 12 + i * 8)
        check(slot not in blobs and 12 + count * 8 <= p <= total - 8, "slot index")
        length, = struct.unpack_from(">I", block, p + 4)
        check(8 <= length <= total - p, "slot range")
        blobs[slot] = block[p:p + length]
    return b, sig, blobs


def code_directory(root):
    """Verify the sealed bytes before making an identity available to the board build."""
    b, sig, blobs = signature_slots(root)
    if blobs.get(0x10000) == struct.pack(">II", 0xfade0b01, 8):
        del blobs[0x10000]  # empty CMS wrapper in ad-hoc signatures
    check(set(blobs) == {0, 2, 5, 7}, "unexpected code signature slots " + str(sorted(blobs)))
    cd = blobs[0]
    magic, length, version, flags, offset, name, ns, pages, limit, width, alg, _, power = struct.unpack_from(">9I4B", cd)
    check(magic == 0xfade0c02 and version >= 0x20400 and length == len(cd) and
          (width, alg, ns) == (32, 2, 7) and limit == sig[0] and power in (12, 14), "CodeDirectory")
    check(flags & 0x10002 == 0x10002 and 44 <= name < offset - ns * 32 and
          cd[name:offset - ns * 32].startswith(IDENT.encode() + b"\0"), "identity and runtime")
    step = 1 << power
    check(pages == (limit + step - 1) // step and offset + pages * 32 == len(cd), "code layout")
    for i in range(pages):
        digest = sha256(b[i*step:min((i+1)*step, limit)]).digest()
        check(cd[offset + i*32:offset + (i+1)*32] == digest, "executable page " + str(i))
    contents = root / BUNDLE / "Contents"
    info = (contents / "Info.plist").read_bytes()
    resources = (contents / "_CodeSignature/CodeResources").read_bytes()
    check(plistlib.loads(info) == INFO and plistlib.loads((root / JOB).read_bytes()) == LAUNCH, "bundle or launch job")
    check(plistlib.loads(blobs[5][8:]) == ENT, "unexpected entitlement")
    data = {1: info, 2: blobs[2], 3: resources, 5: blobs[5], 7: blobs[7]}
    for j in range(1, ns + 1):
        expected = sha256(data[j]).digest() if j in data else bytes(32)
        check(cd[offset - j*32:offset - (j-1)*32] == expected, "special slot " + str(j))
    return sha256(cd).hexdigest()


def stage(source, dest, signer):
    check(not dest.exists(), "choose a fresh staging directory")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        folder = Path(tmp)
        root = folder / "component" / "root"
        binary = root / MACH
        binary.parent.mkdir(parents=True)
        shutil.copyfile(source, binary)
        binary.chmod(0o755)
        (root / JOB).parent.mkdir(parents=True)
        (root / JOB).write_bytes(plistlib.dumps(LAUNCH))
        (binary.parents[1] / "Info.plist").write_bytes(plistlib.dumps(INFO))
        ent = folder / "camera.plist"
        ent.write_bytes(plistlib.dumps(ENT))
        config = folder / "empty.toml"
        config.write_text("", encoding="ascii")
        if signer == Path("/usr/bin/codesign"):
            subprocess.run([signer, "--force", "--sign", "-", "--options", "runtime", "--timestamp=none",
                            "--generate-entitlement-der", "--entitlements", ent, root / BUNDLE], check=True)
            subprocess.run([signer, "--verify", "--strict", root / BUNDLE], check=True)
            info = subprocess.check_output([signer, "-d", "--verbose=4", root / BUNDLE],
                                           stderr=subprocess.STDOUT, text=True)
            found = re.findall(r"^CandidateCDHashFull sha256=([0-9a-f]{64})$", info, re.M)
            check(len(found)==1 and "Identifier="+IDENT+"\n" in info and "Signature=adhoc" in info
                  and "runtime" in info and "CDHash="+found[0][:40]+"\n" in info, "signed OS service")
            cd = found[0]
            _, _, slots = signature_slots(root)
            check(sha256(slots[0]).hexdigest() == cd, "codesign and Mach-O disagree")
            check(slots[5][:4] == bytes.fromhex("fade7171") and
                  plistlib.loads(slots[5][8:]) == ENT and 7 in slots, "signed entitlements")
        else:
            # rcodesign treats a Windows drive colon as the optional bundle scope separator.
            subprocess.run([str(signer), "sign", "--config-file", config.name, "--code-signature-flags", "runtime",
                            "--digest", "sha256", "--entitlements-xml-file", ent.name, root / BUNDLE],
                           cwd=folder, check=True)
            cd = code_directory(root)
        binary.chmod(0o755)
        files = {p.relative_to(root).as_posix(): sha256(p.read_bytes()).hexdigest()
                 for p in sorted(root.rglob("*")) if p.is_file()}
        manifest = dict(bundle=IDENT, cdhash=cd[:40], codeDirectorySHA256=cd,
                        files=files, format=1, signature="adhoc", sourceSHA256=sha256(source.read_bytes()).hexdigest())
        (root.parent / "identity.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="ascii")
        root.parent.rename(dest)
        print("Local component sealed. System registration pending. CDHash", cd[:40])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--signer", type=Path, required=True)
    args = parser.parse_args()
    stage(args.binary.resolve(strict=True), args.destination.resolve(), args.signer.resolve(strict=True))
