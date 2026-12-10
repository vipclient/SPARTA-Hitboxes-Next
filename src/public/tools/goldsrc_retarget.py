"""GoldSrc MDL retargeting for compatible CS 1.6 player rigs."""

import struct

LIMIT = 32 * 1024 * 1024


def integer(data, offset):
    return struct.unpack_from("<i", data, offset)[0]


def check_span(data, offset, count, stride):
    if count < 0 or (count and (offset < 244 or offset + count * stride > len(data))):
        raise ValueError(f"invalid MDL table at {offset}, {count} x {stride}")


def string_at(data, offset, width):
    return data[offset:offset + width].split(b"\0", 1)[0]


class Mdl:
    def __init__(self, data):
        if not 244 <= len(data) <= LIMIT or data[:8] != b"IDST\x0a\x00\x00\x00" or integer(data, 72) != len(data):
            raise ValueError("expected a complete GoldSrc IDST v10 model")
        self.data = data
        self.bones = self.table(140, 112, 128)
        self.boxes = self.table(156, 32, 128)
        self.sequences = self.table(164, 176, 2048)
        self.groups = self.table(172, 104, 32)
        self.parts = self.table(204, 76, 32)
        self.names = [string_at(data, offset, 32) for offset in self.bones]
        self.parents = [integer(data, offset + 32) for offset in self.bones]
        if len(set(self.names)) != len(self.bones) or any(parent >= i or parent < -1 for i, parent in enumerate(self.parents)):
            raise ValueError("invalid bone names or hierarchy")
        if any(not 0 <= integer(data, o) < len(self.bones) for o in self.boxes):
            raise ValueError("invalid hitbox bone")

    def table(self, offset, size, max_count):
        count, start = struct.unpack_from("<ii", self.data, offset)
        if not 0 <= count <= max_count:
            raise ValueError(f"invalid count at {offset}")
        check_span(self.data, start, count, size)
        return range(start, start + count * size, size)

    def submodels(self):
        for part in self.parts:
            count, base, start = struct.unpack_from("<iii", self.data, part + 64)
            if not 0 < count <= 64 or base < 1:
                raise ValueError("invalid bodygroup")
            check_span(self.data, start, count, 112)
            yield count, base, range(start, start + count * 112, 112)

    def appearance(self, body, skin):
        capacity = 1
        for count, base, _ in self.submodels():
            if base != capacity:
                raise ValueError("unexpected bodygroup radix")
            capacity *= count
        return 0 <= body < capacity and 0 <= skin < integer(self.data, 196)

    def model_box_records(self):
        return sorted((self.names[integer(self.data, o)], self.data[o + 4:o + 32]) for o in self.boxes)


def animation_track(data, offset, frames):
    begin = offset
    remaining = frames
    while remaining > 0:
        if offset < 244 or offset + 2 > len(data):
            raise ValueError("invalid animation track offset")
        valid, total = data[offset:offset + 2]
        end = offset + 2 + valid * 2
        if not 0 < valid <= total or end > len(data):
            raise ValueError("invalid animation run")
        remaining -= total
        if remaining == 0:
            # The renderer can ask for the next sample at the end of the sequence.
            return data[begin:end] + b"\x01\x01" + data[end - 2:end]
        offset = end
    return data[begin:offset]


def append_table(output, data):
    output.extend(b"\0" * (-len(output) % 4))
    start = len(output)
    output.extend(data)
    return start


def prepare_model(custom, ref, alias):
    # Version 1 handles embedded files and models with a named subset of the stock rig.
    if any(len(m.groups) != 1 or integer(m.data, 180) < 1 or integer(m.data, 184) < 244 for m in (custom, ref)):
        raise ValueError("external textures or animation groups require a manual build")
    if len(custom.sequences) != len(ref.sequences) or custom.model_box_records() != ref.model_box_records():
        raise ValueError("sequence or hitbox layout requires manual review")

    ref_bones = {name: i for i, name in enumerate(ref.names)}
    mapping = [ref_bones.get(name, -1) for name in custom.names]
    if -1 in mapping or any(ref.parents[mapping[i]] != (mapping[parent] if parent >= 0 else -1)
                            for i, parent in enumerate(custom.parents)):
        raise ValueError("the skin requires manual rig retargeting")

    # Keep the skin's bone order so the renderer uses its original vertex and normal bindings.
    # Keep all Studio metadata ahead of embedded texture pixels.
    texture_data = integer(custom.data, 188)
    textures = custom.table(180, 80, 256)
    if not textures or not textures.stop <= texture_data < len(custom.data):
        raise ValueError("embedded textures have an unsupported layout")
    for texture in textures:
        width, height, pixels = struct.unpack_from("<iii", custom.data, texture + 68)
        if width < 1 or height < 1 or pixels < texture_data or pixels + width * height + 768 > len(custom.data):
            raise ValueError("invalid embedded texture extent")
    output = bytearray(custom.data[:texture_data])
    inverse = {bone: i for i, bone in enumerate(mapping)}
    for i, (offset, canonical) in enumerate(zip(custom.bones, mapping)):
        source = ref.bones[canonical]
        output[offset:offset + 112] = ref.data[source:source + 112]
        struct.pack_into("<i", output, offset + 32, custom.parents[i])

    controls = ref.table(148, 24, 32)
    used = sorted({controller for offset in custom.bones
                   for controller in struct.unpack_from("<6i", output, offset + 40) if controller >= 0})
    ordered = {controller: i for i, controller in enumerate(used)}
    if any(controller >= len(controls) for controller in used):
        raise ValueError("invalid bone controller index")
    if used:
        start = append_table(output, b"".join(ref.data[controls[c]:controls[c] + 24] for c in used))
        struct.pack_into("<ii", output, 148, len(used), start)
    else:
        struct.pack_into("<ii", output, 148, 0, 0)
    for controller, i in ordered.items():
        offset = controls[controller]
        bone = integer(ref.data, offset)
        if bone >= 0 and bone not in inverse:
            raise ValueError("controller targets a bone absent from this skin")
        if bone >= 0:
            struct.pack_into("<i", output, start + 24 * i, inverse[bone])
    for offset in custom.bones:
        indices = struct.unpack_from("<6i", output, offset + 40)
        struct.pack_into("<6i", output, offset + 40, *(ordered.get(c, -1) for c in indices))

    original_seq = append_table(output, ref.data[ref.sequences.start:ref.sequences.stop])
    group_start = append_table(output, ref.data[ref.groups.start:ref.groups.stop])
    struct.pack_into("<ii", output, 164, len(ref.sequences), original_seq)
    struct.pack_into("<ii", output, 172, len(ref.groups), group_start)
    if integer(ref.data, 236):
        count, index = struct.unpack_from("<ii", ref.data, 236)
        check_span(ref.data, index, count * count, 1)
        struct.pack_into("<ii", output, 236, count, len(output))
        output.extend(ref.data[index:index + count * count])
    else:
        struct.pack_into("<ii", output, 236, 0, 0)

    for i, offset in enumerate(ref.sequences):
        if integer(ref.data, offset + 156) or integer(ref.data, offset + 88) or integer(ref.data, offset + 92):
            raise ValueError("unexpected external or automatic motion data in the reference")
        destination = original_seq + i * 176
        motion_bone = integer(ref.data, offset + 72)
        if motion_bone not in inverse:
            raise ValueError("sequence uses a motion bone absent from this skin")
        struct.pack_into("<i", output, destination + 72, inverse[motion_bone])
        for field, stride in ((48, 76), (60, 20)):
            count, start = struct.unpack_from("<ii", ref.data, offset + field)
            check_span(ref.data, start, count, stride)
            new = append_table(output, ref.data[start:start + count * stride]) if count else 0
            struct.pack_into("<i", output, destination + field + 4, new)

        frames = integer(ref.data, offset + 56)
        blends, anim = struct.unpack_from("<ii", ref.data, offset + 120)
        if not 0 < frames <= 4096 or blends not in (1, 2, 4, 9):
            raise ValueError("unsupported Studio animation frame or blend count")
        check_span(ref.data, anim, blends * len(ref.bones), 12)
        anim_start = append_table(output, bytes(blends * len(mapping) * 12))
        struct.pack_into("<i", output, destination + 124, anim_start)
        tracks = {}
        for blend in range(blends):
            for index, bone in enumerate(mapping):
                record = anim + (blend * len(ref.bones) + bone) * 12
                dest_record = anim_start + (blend * len(mapping) + index) * 12
                for axis, rel in enumerate(struct.unpack_from("<6H", ref.data, record)):
                    if not rel:
                        continue
                    key = record + rel
                    if key not in tracks:
                        tracks[key] = len(output)
                        output.extend(animation_track(ref.data, key, frames))
                    delta = tracks[key] - dest_record
                    if not 0 < delta <= 65535:
                        raise ValueError("animation channel exceeds the IDST 16-bit offset")
                    struct.pack_into("<H", output, dest_record + axis * 2, delta)

    moved = append_table(output, custom.data[texture_data:])
    struct.pack_into("<i", output, 188, moved)
    for texture in textures:
        pixels = integer(custom.data, texture + 76)
        struct.pack_into("<i", output, texture + 76, moved + pixels - texture_data)
    output[8:72] = f"{alias}.mdl".encode().ljust(64, b"\0")
    struct.pack_into("<i", output, 72, len(output))
    result = Mdl(bytes(output))
    assert result.model_box_records() == ref.model_box_records()
    assert result.names == custom.names and result.parents == custom.parents
    return result

