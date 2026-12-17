"""Taiwan radio partition table must leave the badge's factory area alone.

The factory layout of the FoloToy AI Passport keeps cardid (device identity)
at 0x410000, then a storage filesystem, netcfg and the recovery installer up to
the end of Flash. A community play that claimed the whole 8 MB has already
damaged one badge's installer, so this firmware stops at 0x410000.
"""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
PROTECTED_START = 0x410000
APP_ROOM = 0x300000  # the radio app is about 2.5 MB; keep it a clear margin


def rows():
    out = []
    for line in (ROOT / "partitions.csv").read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        name, ptype, sub, off, size = [c.strip() for c in line.split(",")[:5]]
        out.append((name, ptype, sub, int(off, 0), int(size, 0)))
    return out


class TwRadioPartitions(unittest.TestCase):
    def test_nothing_reaches_the_factory_area(self):
        for name, _, _, off, size in rows():
            self.assertLessEqual(off + size, PROTECTED_START, f"{name} overlaps 0x410000-0x800000")

    def test_app_partition_has_room(self):
        table = {r[0]: r for r in rows()}
        self.assertIn("factory", table)
        _, ptype, sub, off, size = table["factory"]
        self.assertEqual((ptype, sub, off), ("app", "factory", 0x10000))
        self.assertGreaterEqual(size, APP_ROOM)

    def test_nvs_keeps_its_place(self):
        # Wi-Fi credentials, station and volume live here; moving it would
        # forget them on every badge that was set up before.
        table = {r[0]: r for r in rows()}
        self.assertEqual(table["nvs"][3:], (0x9000, 0x6000))


if __name__ == "__main__":
    unittest.main()
