#!/usr/bin/env python3
"""Convertit anims.json (Pocket Pikachu web) en src/anims.h pour l'ESP32.

Format source : chaque image est une liste de chaînes "num-N" (pixels allumés),
N = y * 36 + x sur une grille 36 x 30.  Les images sont rangées dans des
objets / listes imbriqués (ex. standBasic.stand, clock.hours[3]).

Sortie :
  - ANIM_FRAMES[n][135] : bitmaps 1 bit/pixel, MSB en premier (const -> flash)
  - F_<CHEMIN>          : index de chaque image (ex. F_STANDBASIC_STAND,
                          F_CLOCK_HOURS_3)
  - ANIMS[] / A_<NOM>   : index des animations = chaque conteneur qui possède
                          des images directes (nom, nombre d'images, indices)

Usage : python3 tools/gen_anims.py <anims.json> <src/anims.h>
"""
import json
import re
import sys

W, H = 36, 30
NPIX = W * H
NBYTES = (NPIX + 7) // 8


def ident(path):
    s = re.sub(r"[^0-9A-Za-z]+", "_", path).strip("_").upper()
    return s


def is_frame(o):
    return isinstance(o, list) and all(isinstance(x, str) for x in o)


def main(src, dst):
    with open(src, encoding="utf-8") as f:
        data = json.load(f)

    frames = []  # (path, bytes)
    anims = []   # (name, [frame indices], [frame labels])

    def to_bits(lst, path):
        b = bytearray(NBYTES)
        for s in lst:
            m = re.fullmatch(r"num-(\d+)", s)
            if not m:
                raise ValueError(f"{path}: entrée invalide {s!r}")
            n = int(m.group(1))
            if not 0 <= n < NPIX:
                raise ValueError(f"{path}: pixel hors grille {n}")
            b[n >> 3] |= 0x80 >> (n & 7)
        return bytes(b)

    def walk(obj, path):
        if isinstance(obj, dict):
            items = list(obj.items())
            sep = "."
        else:
            items = [(str(i), v) for i, v in enumerate(obj)]
            sep = "."
        direct, labels = [], []
        children = []
        for k, v in items:
            p = f"{path}{sep}{k}" if path else k
            if is_frame(v):
                frames.append((p, to_bits(v, p)))
                direct.append(len(frames) - 1)
                labels.append(k)
            elif isinstance(v, (dict, list)):
                children.append((p, v))
        if direct and path:
            anims.append((path, direct, labels))
        for p, v in children:
            walk(v, p)

    # Une image isolée au premier niveau (ex. "standLeft") devient une
    # animation d'une image portant son propre nom.
    for k, v in data.items():
        if is_frame(v):
            frames.append((k, to_bits(v, k)))
            anims.append((k, [len(frames) - 1], [k]))
        else:
            walk(v, k)

    seen = set()
    out = []
    w = out.append
    w("// Fichier généré par tools/gen_anims.py - NE PAS MODIFIER À LA MAIN")
    w("#pragma once")
    w("#include <stdint.h>")
    w("#include <stddef.h>")
    w("")
    w(f"#define ANIM_W {W}")
    w(f"#define ANIM_H {H}")
    w(f"#define ANIM_FRAME_BYTES {NBYTES}")
    w(f"#define ANIM_FRAME_COUNT {len(frames)}")
    w(f"#define ANIM_COUNT {len(anims)}")
    w("")
    w("// Indices des images")
    w("enum FrameId : uint16_t {")
    for i, (p, _) in enumerate(frames):
        name = "F_" + ident(p)
        if name in seen:
            raise ValueError(f"identifiant en double : {name}")
        seen.add(name)
        w(f"  {name} = {i},")
    w("};")
    w("")
    w("struct AnimInfo {")
    w("  const char* name;")
    w("  uint16_t count;")
    w("  const uint16_t* frames;      // indices dans ANIM_FRAMES")
    w("  const char* const* labels;   // nom de chaque image")
    w("};")
    w("")
    w("enum AnimId : uint16_t {")
    for i, (name, _, _) in enumerate(anims):
        w(f"  A_{ident(name)} = {i},")
    w("};")
    w("")
    w(f"extern const uint8_t ANIM_FRAMES[{len(frames)}][{NBYTES}];")
    w(f"extern const AnimInfo ANIMS[{len(anims)}];")
    w("")
    w("static inline const uint8_t* animFrame(uint16_t frameId) {")
    w("  return frameId < ANIM_FRAME_COUNT ? ANIM_FRAMES[frameId] : nullptr;")
    w("}")
    w("static inline const uint8_t* animFrameOf(uint16_t animId, uint16_t i) {")
    w("  if (animId >= ANIM_COUNT || i >= ANIMS[animId].count) return nullptr;")
    w("  return ANIM_FRAMES[ANIMS[animId].frames[i]];")
    w("}")
    w("static inline uint16_t animFrameIdOf(uint16_t animId, uint16_t i) {")
    w("  return ANIMS[animId].frames[i];")
    w("}")
    w("")
    w("// Les données ne sont définies que dans UN fichier .cpp (anims.cpp) qui")
    w("// fait #define ANIMS_IMPLEMENTATION avant d'inclure ce fichier.")
    w("#ifdef ANIMS_IMPLEMENTATION")
    w("// Bitmaps : pixel n -> octet n>>3, bit (0x80 >> (n&7)). const => flash.")
    w(f"const uint8_t ANIM_FRAMES[{len(frames)}][{NBYTES}] = {{")
    for p, b in frames:
        hexs = ",".join(f"0x{x:02X}" for x in b)
        w(f"  /* {p} */ {{{hexs}}},")
    w("};")
    w("")
    for i, (name, idx, labels) in enumerate(anims):
        w(f"static const uint16_t ANIM_IDX_{i}[] = {{{','.join(map(str, idx))}}};")
        lab = ",".join(json.dumps(l) for l in labels)
        w(f"static const char* const ANIM_LBL_{i}[] = {{{lab}}};")
    w("")
    w(f"const AnimInfo ANIMS[{len(anims)}] = {{")
    for i, (name, idx, _) in enumerate(anims):
        w(f"  {{{json.dumps(name)}, {len(idx)}, ANIM_IDX_{i}, ANIM_LBL_{i}}},")
    w("};")
    w("#endif  // ANIMS_IMPLEMENTATION")
    w("")

    with open(dst, "w", encoding="utf-8") as f:
        f.write("\n".join(out))
    print(f"{len(frames)} images, {len(anims)} animations, "
          f"{len(frames) * NBYTES} octets de bitmaps -> {dst}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
