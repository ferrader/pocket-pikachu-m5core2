#!/usr/bin/env python3
"""Génère src/alarm_sound.h (sonnerie de l'alarme) à partir d'un fichier audio.

Conversion par ffmpeg : mono, RATE Hz, PCM 8 bits non signé (128 = silence), durée limitée,
filtre passe-haut (le petit haut-parleur ne rend pas les graves), compression dynamique
(désactivable par --no-compress), fondus d'entrée / sortie
pour éviter un « clic » à chaque répétition de l'extrait.

Usage :
  python3 tools/gen_alarm_sound.py ~/Téléchargements/pika-pikachu.mp3
  python3 tools/gen_alarm_sound.py son.mp3 --rate 8000 --duration 8.5 --start 0
"""
import argparse
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input", help="fichier audio source (mp3, wav, ...)")
    ap.add_argument("--rate", type=int, default=8000, help="taux d'échantillonnage (Hz), défaut 8000")
    ap.add_argument("--start", type=float, default=0.0, help="début de l'extrait (s), défaut 0")
    ap.add_argument("--duration", type=float, default=8.5,
                    help="durée de l'extrait (s), défaut 8.5 (coupure sur le silence à ~8.4 s)")
    ap.add_argument("--fade", type=float, default=0.03, help="fondu d'entrée / sortie (s)")
    ap.add_argument("--no-compress", action="store_true",
                    help="sans compression dynamique (par défaut : compresseur + limiteur, plus fort)")
    ap.add_argument("--out", default=str(ROOT / "src" / "alarm_sound.h"), help="en-tête généré")
    a = ap.parse_args()

    fade_out_start = max(0.0, a.duration - a.fade)
    # Compression : remonte les passages faibles (meilleure utilisation des 8 bits, sonnerie
    # plus audible sur le petit haut-parleur) ; le limiteur évite toute saturation.
    comp = "" if a.no_compress else \
        "acompressor=threshold=-24dB:ratio=4:attack=5:release=80:makeup=10dB,alimiter=limit=0.95,"
    af = (f"highpass=f=250,{comp}afade=t=in:st=0:d={a.fade},"
          f"afade=t=out:st={fade_out_start:.3f}:d={a.fade}")
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-ss", str(a.start), "-t", str(a.duration),
           "-i", a.input, "-af", af, "-ac", "1", "-ar", str(a.rate), "-f", "u8", "-"]
    try:
        pcm = subprocess.run(cmd, check=True, stdout=subprocess.PIPE).stdout
    except FileNotFoundError:
        sys.exit("ffmpeg introuvable : installez-le pour régénérer le son")
    if not pcm:
        sys.exit("ffmpeg n'a produit aucun échantillon")
    # Normalisation de crête : écart max à 128 ramené à 124 (toute la plage 8 bits, sans écrêtage).
    peak = max(abs(b - 128) for b in pcm)
    if peak:
        k = 124.0 / peak
        pcm = bytes(min(255, max(0, round(128 + (b - 128) * k))) for b in pcm)

    src = pathlib.Path(a.input).name
    lines = [
        "#pragma once",
        "// Fichier GÉNÉRÉ par tools/gen_alarm_sound.py : ne pas modifier à la main.",
        f"// Source : {src} ; extrait {a.start:g} s + {a.duration:g} s ; mono {a.rate} Hz ;",
        "// PCM 8 bits non signé (128 = silence). Tableau const : placé en flash (rodata) sur ESP32.",
        "#include <stdint.h>",
        "",
        f"static constexpr uint32_t ALARM_PCM_RATE = {a.rate};",
        f"static constexpr uint32_t ALARM_PCM_LEN = {len(pcm)};   // {len(pcm) / a.rate:.2f} s",
        "static const uint8_t ALARM_PCM[ALARM_PCM_LEN] = {",
    ]
    for i in range(0, len(pcm), 24):
        lines.append("  " + ",".join(str(b) for b in pcm[i:i + 24]) + ",")
    lines += ["};", ""]
    pathlib.Path(a.out).write_text("\n".join(lines), encoding="utf-8")
    print(f"{a.out} : {len(pcm)} octets, {len(pcm) / a.rate:.2f} s à {a.rate} Hz")


if __name__ == "__main__":
    main()
