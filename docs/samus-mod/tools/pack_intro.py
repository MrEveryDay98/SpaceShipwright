"""Packs the user's intro and ending exports (ship interior, VRECS, Samus's animations) into a mod archive.

usage: python pack_intro.py <OOTSamus export dir> <out.o2r> [scene export dir]
Copies alt/objects/object_shipinterior and object_vrecs as-is (their references already carry objects/) and converts
the Fast64 C animations in ANIMS to binary OANM resources.
With a scene export dir (the HM64 Scene Exporter's export path, holding scenes/shared/besitu_scene), every file under
its scenes/ folder goes in at the same path, replacing the Ganondorf test room.
"""
import pathlib, re, struct, sys, zipfile

OBJECTS = ["object_shipinterior", "object_vrecs"]
ANIMS = {
    "samusIntroSitting.c": "objects/object_samus/gSamusIntroSittingAnim",
    "samusEndingStandup.c": "objects/object_samus/gSamusEndingStandUpAnim",
}


def numbers(body):
    return [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\d+", body)]


def convert(c_text):
    frame_data = re.search(r"s16 \w+FrameData\[\d+\] = \{(.*?)\};", c_text, re.S).group(1)
    joints = re.search(r"JointIndex \w+JointIndices\[\d+\] = \{(.*?)\};", c_text, re.S).group(1)
    header = re.search(r"AnimationHeader \w+ = \{ \{ (\d+) \}, \w+, \w+, (\d+) \};", c_text)
    values = numbers(frame_data)
    indices = numbers(joints)
    assert len(indices) % 3 == 0
    frame_count, static_max = int(header.group(1)), int(header.group(2))
    out = bytearray(64)
    struct.pack_into("<BBBBII", out, 0, 0, 1, 0, 0, 0x4F414E4D, 0)
    out += struct.pack("<Ih", 0, frame_count)
    out += struct.pack("<I", len(values)) + struct.pack("<%dH" % len(values), *values)
    out += struct.pack("<I", len(indices) // 3) + struct.pack("<%dH" % len(indices), *indices)
    out += struct.pack("<h", static_max)
    return bytes(out), frame_count, len(indices) // 3


def main():
    export, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name in OBJECTS:
            for f in sorted((export / "alt" / "objects" / name).iterdir()):
                if f.is_file():
                    z.writestr(f"objects/{name}/{f.name}", f.read_bytes())
        for src, path in ANIMS.items():
            data, frames, joints = convert((export / "animations" / src).read_text())
            z.writestr(path, data)
            print(f"{path}: {frames} frames, {joints} joints")
        if len(sys.argv) > 3:
            scene_root = pathlib.Path(sys.argv[3])
            for f in sorted((scene_root / "scenes").rglob("*")):
                if f.is_file():
                    z.writestr(f.relative_to(scene_root).as_posix(), f.read_bytes())
                    print("scene:", f.relative_to(scene_root).as_posix())
    print("wrote", out)


if __name__ == "__main__":
    main()
