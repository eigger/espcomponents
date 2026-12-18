"""Melody pattern parsing for pitch_detector `on_melody` (design 6.3).

Notes are English (`C`, `C#`, `Db`, `C4`, `Bb3`) or Korean solfege (`도 레 미 파 솔 라 시`, `도#`, `레b4`), mixed freely.
The result is a list of MIDI numbers (C4 = 60).  A note without an octave is placed in octave 4: for `pitch_class`
only the name matters, for `relative` this means the melody is read as written within one octave (C D E rises,
B C falls by 11 semitones).  Write the octave where a melody wraps around (`A4 B4 C5`).  `absolute` needs octaves.
"""

import re

import esphome.config_validation as cv

DEFAULT_OCTAVE = 4
MIN_NOTES = 3
RECOMMENDED_NOTES = 5

MATCH_MODES = ("relative", "pitch_class", "absolute")

_PITCH_CLASS = {
    "C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11,
    "도": 0, "레": 2, "미": 4, "파": 5, "솔": 7, "라": 9, "시": 11,
}  # fmt: skip

_NOTE_RE = re.compile(r"^([A-G도레미파솔라시])([#b]?)(-?[0-9])?$")


def parse_note(token, require_octave=False):
    """Returns the MIDI number of one note token."""
    match = _NOTE_RE.match(token)
    if match is None:
        raise cv.Invalid(
            f"Invalid note '{token}': use C, C#, Db, C4, Bb3 or 도 레 미 파 솔 라 시 (with optional #/b and octave)"
        )
    name, accidental, octave = match.groups()
    if octave is None:
        if require_octave:
            raise cv.Invalid(f"Note '{token}' needs an octave (e.g. '{token}4') for match mode 'absolute'")
        octave = DEFAULT_OCTAVE
    midi = 12 * (int(octave) + 1) + _PITCH_CLASS[name] + {"#": 1, "b": -1, "": 0}[accidental]
    if not 0 <= midi <= 127:
        raise cv.Invalid(f"Note '{token}' is outside the MIDI range (C-1 to G9)")
    return midi


def split_notes(value):
    """Accepts a space separated string or a list; returns the list of tokens."""
    if isinstance(value, str):
        tokens = value.split()
    elif isinstance(value, list):
        tokens = [str(item).strip() for item in value]
    else:
        raise cv.Invalid("notes must be a space separated string or a list of notes")
    return tokens


def parse_notes(value, mode="relative"):
    """Tokens (string or list) -> MIDI numbers.  Raises cv.Invalid for bad names, a missing octave in absolute mode
    and fewer than MIN_NOTES notes."""
    tokens = split_notes(value)
    notes = [parse_note(token, require_octave=mode == "absolute") for token in tokens]
    if len(notes) < MIN_NOTES:
        raise cv.Invalid(f"A melody needs at least {MIN_NOTES} notes, got {len(notes)}")
    return notes


def merged_length(notes, mode):
    """Number of notes left after collapsing consecutive repeats (the comparison used by merge_repeats)."""
    key = (lambda n: n % 12) if mode == "pitch_class" else (lambda n: n)
    return sum(1 for i, n in enumerate(notes) if i == 0 or key(n) != key(notes[i - 1]))
