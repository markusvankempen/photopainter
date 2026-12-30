#!/usr/bin/env python3
"""Pack literature-clock passages for the PhotoPainter.

Writes one file per hour, sdcard/quotes/HH.txt. Each line is:

    MM|time phrase|sentence|title|author

Reads Gutenberg entries from otherstuff/pd-time-gutenberg.txt. A basic
word filter excludes some offensive language; it is not comprehensive.
The Pico font is ASCII, so accents and curly quotes are folded first.
"""

from __future__ import annotations

import html
import re
import unicodedata
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / "sdcard"
GUTENBERG_SRC = OUT.parent / "otherstuff" / "pd-time-gutenberg.txt"
BLOCKED_WORDS = re.compile(
    r"\b(?:nigg(?:er|ers|a|as)|fagg?ots?|kikes?|spics?|chinks?|"
    r"fuck(?:s|ed|ing)?|motherfuck\w*|cunt(?:s)?|porn\w*|"
    r"rap(?:e|es|ed|ist|ists|ing))\b",
    re.IGNORECASE,
)

PUNCT = {
    "\u2018": "'",
    "\u2019": "'",
    "\u201a": "'",
    "\u201c": '"',
    "\u201d": '"',
    "\u201e": '"',
    "\u2013": "-",
    "\u2014": "-",
    "\u2212": "-",
    "\u2026": "...",
    "\u00a0": " ",
    "\u00ab": '"',
    "\u00bb": '"',
}


def ascii_fold(text: str) -> str:
    text = html.unescape(text)
    text = re.sub(r"<br\s*/?>", " ", text, flags=re.I)
    text = re.sub(r"<[^>]+>", "", text)
    for src, dst in PUNCT.items():
        text = text.replace(src, dst)
    text = unicodedata.normalize("NFKD", text)
    text = "".join(ch for ch in text if not unicodedata.combining(ch))
    text = "".join(ch if 32 <= ord(ch) <= 126 else " " for ch in text)
    text = text.replace("|", "/")
    text = re.sub(r"[ \t]+", " ", text).strip()
    return text


def ambiguous_times(phrase: str) -> list[tuple[int, int]]:
    phrase = ascii_fold(phrase).lower().replace("-", " ")
    if "midnight" in phrase:
        return [(0, 0)]
    if "noon" in phrase:
        return [(12, 0)]

    hours = {
        "one": 1, "two": 2, "three": 3, "four": 4, "five": 5, "six": 6,
        "seven": 7, "eight": 8, "nine": 9, "ten": 10, "eleven": 11, "twelve": 12,
    }
    hours.update({str(hour): hour for hour in range(1, 13)})
    if match := re.fullmatch(r"(\d{1,2}):(\d{2})", phrase):
        hour, minute = map(int, match.groups())
        if not 1 <= hour <= 12 or minute > 59:
            raise ValueError(f"invalid ambiguous time: {phrase!r}")
        return [(hour % 12, minute), (hour % 12 + 12, minute)]
    if match := re.fullmatch(r"(\w+) o'clock", phrase):
        hour, offset = match.group(1), 0
    elif match := re.fullmatch(r"half past (\w+)", phrase):
        hour, offset = match.group(1), 30
    elif match := re.fullmatch(r"(?:a )?quarter (past|after|before|to|of) (\w+)", phrase):
        hour = match.group(2)
        offset = -15 if match.group(1) in {"before", "to", "of"} else 15
    elif match := re.fullmatch(
        r"(five|ten|fifteen|twenty|twenty five) minutes (before|to|of|past|after) (\w+)",
        phrase,
    ):
        hour = match.group(3)
        offset = {"five": 5, "ten": 10, "fifteen": 15, "twenty": 20,
                  "twenty five": 25}[match.group(1)]
        if match.group(2) in {"before", "to", "of"}:
            offset = -offset
    else:
        raise ValueError(f"unrecognised time phrase: {phrase!r}")
    if hour not in hours:
        raise ValueError(f"unrecognised hour: {hour!r}")
    total = (hours[hour] * 60 + offset) % (12 * 60)
    return [(total // 60, total % 60), (total // 60 + 12, total % 60)]


def quote_key(hour: int, minute: int, sentence: str) -> tuple[int, int, str]:
    return hour, minute, re.sub(r"[^a-z0-9]", "", ascii_fold(sentence).lower())


def add_gutenberg(by_hour: list[list[str]]) -> tuple[int, int, int]:
    seen = set()
    for hour, lines in enumerate(by_hour):
        for line in lines:
            minute, _, sentence, _, _ = line.rstrip("\n").split("|")
            seen.add(quote_key(hour, int(minute), sentence))

    lines = GUTENBERG_SRC.read_text(encoding="utf-8").splitlines()
    times: list[tuple[int, int]] | None = None
    in_sections = False
    added = duplicates = filtered = shortened = 0
    entries = 0
    for i, line in enumerate(lines):
        if re.fullmatch(r"\d{2}:\d{2}", line):
            hour, minute = map(int, line.split(":"))
            if hour > 23 or minute > 59:
                raise ValueError(f"invalid time section: {line}")
            times = [(hour, minute)]
            in_sections = True
        elif line == "Time of day not stated":
            times = None
            in_sections = True
        elif line == "What was scanned":
            break
        elif line.startswith("Project Gutenberg: "):
            if not in_sections or i == 0:
                raise ValueError(f"Gutenberg entry outside a time section at line {i + 1}")
            attribution = lines[i - 1] if i >= 2 else ""
            marked = lines[i - 2] if i >= 2 else ""
            phrases = re.findall(r"«([^«»]+)»", marked)
            if not attribution.startswith("— ") or len(phrases) != 1:
                raise ValueError(f"malformed Gutenberg entry at line {i + 1}")
            entries += 1
            if BLOCKED_WORDS.search(ascii_fold(marked + " " + attribution)):
                filtered += 1
                continue
            phrase = ascii_fold(phrases[0])
            sentence = ascii_fold(marked.replace("«", "").replace("»", "").replace("_", ""))
            if len(sentence) > 680 or len(phrase) > 79 or phrase.lower() not in sentence.lower():
                raise ValueError(f"Gutenberg passage cannot be displayed at line {i + 1}")
            details = re.sub(r" \(died \d{4}\)$", "", attribution[2:])
            parts = details.rsplit(", ", 2)
            if len(parts) == 3:
                title, family, given = parts
                author = f"{given} {family}"
            elif len(parts) == 2:
                title, author = parts
            else:
                raise ValueError(f"missing Gutenberg attribution at line {i + 1}")
            title = ascii_fold(title)
            author = ascii_fold(author)
            if not title or not author:
                raise ValueError(f"empty Gutenberg attribution at line {i + 1}")
            if len(title) > 95 or len(author) > 79:
                shortened += 1
                title = title[:92] + "..." if len(title) > 95 else title
                author = author[:76] + "..." if len(author) > 79 else author
            for hour, minute in times if times is not None else ambiguous_times(phrase):
                key = quote_key(hour, minute, sentence)
                if key in seen:
                    duplicates += 1
                    continue
                by_hour[hour].append(f"{minute:02d}|{phrase}|{sentence}|{title}|{author}\n")
                seen.add(key)
                added += 1
    if not entries:
        raise ValueError("no Gutenberg entries found")
    if not any(by_hour):
        raise ValueError("no displayable Gutenberg entries after filtering")
    if shortened:
        print(f"shortened attribution for {shortened} entries to fit the display")
    return added, duplicates, filtered


def main() -> None:
    by_hour: list[list[str]] = [[] for _ in range(24)]
    added, duplicates, filtered = add_gutenberg(by_hour)
    quote_dir = OUT / "quotes"
    quote_dir.mkdir(parents=True, exist_ok=True)
    for hour, lines in enumerate(by_hour):
        (quote_dir / f"{hour:02d}.txt").write_text("".join(lines), encoding="ascii")

    clock_file = OUT / "clock.txt"
    if not clock_file.exists():
        clock_file.write_text("15\n", encoding="ascii")

    covered = {f"{h:02d}:{m:02d}" for h, lines in enumerate(by_hour) for m in {int(line[:2]) for line in lines}}
    print(f"added {added}, duplicates {duplicates}, filtered {filtered}, minutes {len(covered)}")
    print(f"wrote {quote_dir}")


if __name__ == "__main__":
    main()
