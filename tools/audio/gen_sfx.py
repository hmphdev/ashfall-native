#!/usr/bin/env python3
"""Generate SFX with ElevenLabs. Usage: gen_sfx.py [--dry] [name ...]"""
import json, os, subprocess, sys, urllib.request, pathlib

KEY = os.environ["ELEVENLABS_API_KEY"]
OUT = pathlib.Path(__file__).resolve().parent / "raw"
OUT.mkdir(exist_ok=True)

# name: (prompt, duration, loop)
SOUNDS = {
    # ---- ambience beds (loop, stereo)
    "amb_wind":       ("Empty open landscape wind ambience, seamless loop. Low soft rumble with a thin whistling band that slowly swells and fades in gusts. No birds, no leaves, no music.", 22, True),
    "amb_birds":      ("Distant daytime forest birdsong ambience, seamless loop. Several small birds whistling short 2-6 note songs, spaced apart with quiet gaps. Calm, natural, nothing else.", 22, True),
    "amb_crickets":   ("Night cricket chorus ambience, seamless loop. Steady high-pitched chirps in triple pulses, two insects slightly out of step. Clean and quiet.", 15, True),
    "amb_leaves":     ("Gentle leaf rustle ambience, seamless loop. Broad soft foliage noise rising and falling in slow gusts. No wind whistle, no creaking branches.", 15, True),
    "amb_frogs":      ("Night frogs on wet marsh ground ambience, seamless loop. A few frogs croaking short wet croaks at different pitches, unsynchronized. Sparse, calm.", 15, True),
    "amb_owl":        ("A single owl calling at night, seamless loop. Two soft hoots, the second lower, then a long silence, repeating.", 12, True),
    "amb_bats":       ("Bats flying overhead at night, seamless loop. Fast dry high-pitched chirps in falling sweeps, brief and spaced out.", 12, True),
    "amb_rain":       ("Steady rain on grass and leaves ambience, seamless loop. Soft hiss with individual droplet ticks. No thunder.", 15, True),
    "amb_town":       ("Medieval village crowd murmur ambience, seamless loop. Many indistinct voices, no clear words, an occasional distant laugh or call. Daytime, no music.", 20, True),
    "amb_underwater": ("Submerged underwater ambience, seamless loop. Low rumble, muffled, small bubbles rising occasionally. No breathing.", 15, True),
    "amb_drone":      ("Eerie volcanic wasteland drone ambience, seamless loop. Two deep slowly beating tones and a low ominous rumble. Dark, tense, no melody.", 22, True),
    # ---- world (loop, stereo)
    "world_stream":   ("A fast flowing stream, seamless loop. Clear babbling water, bright and lively.", 15, True),
    "world_lake":     ("A still lake shore, seamless loop. Very calm water with soft small lapping.", 15, True),
    "world_ocean":    ("Ocean shore ambience, seamless loop. Slow swell with waves breaking and draining down wet sand, spaced a few seconds apart. No seagulls.", 22, True),
    "world_fire":     ("A campfire burning close by, seamless loop. Warm soft roar with random crackles and pops. No voices, no wind.", 15, True),
    # ---- one-shots (mono, dry)
    "step_grass":     ("A single footstep on grass, heel then toe. Short, natural, dry, close, no reverb.", 1, False),
    "step_dirt":      ("A single footstep on dry dirt, heel then toe. Short, natural, dry, close, no reverb.", 1, False),
    "step_sand":      ("A single footstep on soft sand, heel then toe. Short, natural, dry, close, no reverb.", 1, False),
    "step_snow":      ("A single footstep on fresh snow, heel then toe, soft crunch. Short, natural, dry, close, no reverb.", 1, False),
    "step_rock":      ("A single footstep on bare rock, heel then toe. Short, natural, dry, close, no reverb.", 1, False),
    "step_water":     ("A single footstep wading through shallow water. Short, natural, dry, close, no reverb.", 1, False),
    "step_ash":       ("A single footstep on soft powdery volcanic ash, heel then toe. Short, natural, dry, close, no reverb.", 1, False),
    "step_wood":      ("A single footstep on a wooden plank floor, heel then toe. Short, natural, dry, close, no reverb.", 1, False),
    "step_stone":     ("A single footstep on a stone floor, heel then toe. Short, natural, dry, close, no reverb.", 1, False),
    "step_leaves":    ("A single footstep on dry fallen leaves, heel then toe, crisp rustle. Short, natural, dry, close, no reverb.", 1, False),
    "hoof":           ("A single horse hoofbeat on packed dirt. Hard bright knock with a short ring. Dry, no reverb.", 1, False),
    "swim_stroke":    ("One swimming stroke, an arm pulling through water past the ear. Short splashy swell with a few bubbles.", 1.5, False),
    "wing_flutter":   ("A gust of wind catching large wings. Broad whoosh that swells then falls away.", 2, False),
    "thunder":        ("A close thunderclap. Sharp crack then a long rolling rumble fading out over six seconds. No rain.", 7, False),
    "fish_plop":      ("A fish breaking the water surface. Short pitched bloop with a tiny splash.", 1.5, False),
    # creature calls
    "cry_hawk":       ("A real red-tailed hawk calling: one long, loud, high-pitched raspy descending kee-eeeee-arr scream, with a wavering piercing whistle and rough vocal texture. The full bird call rises then falls in pitch and trails off naturally. Not a short peep or chirp. Isolated wildlife field recording, no wind, no music, no other animals.", 3, False),
    "cry_crow":       ("A single crow caw, isolated, dry, no background.", None, False),
    "cry_wolf":       ("A single wolf growl and snarl, isolated, dry, no background.", None, False),
    "cry_boar":       ("A wild boar squeal and grunt, isolated, dry, no background.", None, False),
    "cry_deer":       ("A red deer call, isolated, dry, no background.", None, False),
    "cry_rabbit":     ("A rabbit squealing in distress, isolated, dry, no background.", None, False),
    "cry_horse":      ("A horse whinny, isolated, dry, no background.", None, False),
    "cry_owl":        ("A single owl hoot, isolated, dry, no background.", None, False),
    "cry_frog":       ("A single frog croak, isolated, dry, no background.", None, False),
    "cry_bat":        ("A single bat chirp, high and dry, isolated, no background.", None, False),
    "cry_howl":       ("One complete natural wolf howl, beginning from silence. Start with a quiet breath and a low soft rising moan that gradually builds into a full, long, wavering howl, then fades away. Do not start abruptly or mid-howl. Isolated, no other sounds or music.", 6, False),
    # chimes + melee
    "chime_ember":    ("Collecting a magical ember: three bright rising bell notes. Short, clean.", 2, False),
    "chime_waygate":  ("Passing through a magical portal: a slow low chord swell, mysterious.", 3, False),
    "melee_hit":      ("A sword blade cutting into flesh. Short, dry, no reverb.", 1, False),
    "melee_guard":    ("A sword strike blocked by a guarded blade. Short dull metallic impact, dry.", 1, False),
    "melee_deflect":  ("A sword strike deflected with a bright metallic swish. Short, dry.", 1, False),
    "melee_break":    ("A guard breaking: heavy metallic clang with a sword scraping aside. Short, dry.", 1, False),
    "melee_deathblow":("A final killing sword thrust, heavy and final. Short, dry, no reverb.", 1.5, False),
    "melee_clash":    ("Two swords clashing together, sharp metallic ring. Short, dry.", 1, False),
    "melee_escape":   ("A quick sword whoosh as a fighter backs away. Short, dry.", 1, False),
}
TEST_BATCH = ["amb_wind", "step_grass", "thunder", "cry_howl", "cry_hawk", "world_fire",
              "amb_birds", "melee_clash", "chime_waygate", "hoof"]


def gen(name):
    prompt, dur, loop = SOUNDS[name]
    body = {"text": prompt, "loop": loop, "prompt_influence": 0.5}
    if dur is not None:
        body["duration_seconds"] = dur
    req = urllib.request.Request(
        "https://api.elevenlabs.io/v1/sound-generation?output_format=mp3_44100_128",
        data=json.dumps(body).encode(),
        headers={"xi-api-key": KEY, "Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=180) as r:
        data = r.read()
    if len(data) < 1000:
        raise RuntimeError(f"{name}: {data[:300]!r}")
    raw = OUT / f"{name}.mp3"
    raw.write_bytes(data)
    # normalize: 48k, stereo for loops, mono for one-shots, peak -1 dBFS
    wav = OUT / f"{name}.wav"
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(raw),
                    "-ar", "48000", "-ac", "2" if loop else "1",
                    "-af", "loudnorm=I=-20:TP=-1:LRA=11" if loop else "volume=1.0",
                    str(wav)], check=True)
    secs = float(subprocess.check_output(["ffprobe", "-v", "error", "-show_entries", "format=duration",
                                          "-of", "csv=p=0", str(wav)]).decode().strip())
    print(f"ok {name:16s} {secs:5.1f}s  {len(data)//1024:4d} KB", flush=True)


if __name__ == "__main__":
    args = sys.argv[1:]
    dry = "--dry" in args
    names = [a for a in args if not a.startswith("--")] or TEST_BATCH
    for n in names:
        try:
            if dry:
                print("would gen", n)
            else:
                gen(n)
        except Exception as e:
            print("FAIL", n, e, flush=True)
