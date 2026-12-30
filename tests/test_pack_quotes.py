import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import pack_quotes


SOURCE = """09:00
We met at «nine o'clock».
— Emma, Austen, Jane (died 1817)
Project Gutenberg: https://example.com/1

We met at «nine o'clock».
— Emma, Austen, Jane (died 1817)
Project Gutenberg: https://example.com/1

Not from Gutenberg at «nine o'clock».
— Other, Someone, Else (died 1900)
Wikisource: https://example.com/2

Time of day not stated
It was «a quarter to one».
— Emma, Austen, Jane (died 1817)
Project Gutenberg: https://example.com/1

What was scanned
"""


class GutenbergImportTests(unittest.TestCase):
    def test_ambiguous_times_and_boundaries(self):
        examples = {
            "a quarter before one": [(0, 45), (12, 45)],
            "a quarter to twelve": [(11, 45), (23, 45)],
            "twenty-five minutes to three": [(2, 35), (14, 35)],
            "five minutes past twelve": [(0, 5), (12, 5)],
            "10:30": [(10, 30), (22, 30)],
            "half-past Seven": [(7, 30), (19, 30)],
            "before midnight": [(0, 0)],
            "towards noon": [(12, 0)],
        }
        for phrase, expected in examples.items():
            with self.subTest(phrase=phrase):
                self.assertEqual(pack_quotes.ambiguous_times(phrase), expected)
        for phrase in ("some other time", "13:45", "7:99"):
            with self.subTest(phrase=phrase), self.assertRaises(ValueError):
                pack_quotes.ambiguous_times(phrase)

    def test_import_deduplicates_and_preserves_highlight(self):
        by_hour = [[] for _ in range(24)]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "gutenberg.txt"
            path.write_text(SOURCE, encoding="utf-8")
            with patch.object(pack_quotes, "GUTENBERG_SRC", path):
                self.assertEqual(pack_quotes.add_gutenberg(by_hour), (3, 1, 0))
        self.assertEqual(len(by_hour[9]), 1)
        for hour in (0, 12):
            minute, phrase, sentence, title, author = by_hour[hour][0].strip().split("|")
            self.assertEqual((minute, title, author), ("45", "Emma", "Jane Austen"))
            self.assertIn(phrase, sentence)

    def test_filter_and_preserve_existing_interval(self):
        blocked = "fu" + "ck"
        source_text = SOURCE.replace(
            "Time of day not stated",
            f"At «nine o'clock» {blocked}.\n"
            "— Another, Author, Alice (died 1900)\n"
            "Project Gutenberg: https://example.com/3\n\nTime of day not stated",
        )
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source.txt"
            source.write_text(source_text, encoding="utf-8")
            output = root / "card"
            output.mkdir()
            with patch.object(pack_quotes, "GUTENBERG_SRC", source), \
                 patch.object(pack_quotes, "OUT", output):
                pack_quotes.main()
                clock = output / "clock.txt"
                self.assertEqual(clock.read_text(encoding="ascii"), "15\n")
                self.assertNotIn(blocked, (output / "quotes" / "09.txt").read_text())
                clock.write_text("random\n", encoding="ascii")
                pack_quotes.main()
                self.assertEqual(clock.read_text(encoding="ascii"), "random\n")

    def test_invalid_source_does_not_replace_quotes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source.txt"
            source.write_text(SOURCE.replace("a quarter to one", "unrecognised"), encoding="utf-8")
            output = root / "card"
            quote_dir = output / "quotes"
            quote_dir.mkdir(parents=True)
            original = quote_dir / "09.txt"
            original.write_text("existing\n", encoding="ascii")
            with patch.object(pack_quotes, "GUTENBERG_SRC", source), \
                 patch.object(pack_quotes, "OUT", output), \
                 self.assertRaises(ValueError):
                pack_quotes.main()
            self.assertEqual(original.read_text(encoding="ascii"), "existing\n")


if __name__ == "__main__":
    unittest.main()
