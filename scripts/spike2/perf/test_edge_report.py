import tempfile
import unittest
from pathlib import Path

from edge_report import presses, trace, videos


def edge(t, stage, n, v=1):
    return dict(time_us=t, stage=stage, number=n, state=v)


class EdgeReport(unittest.TestCase):
    def test_levels_and_gates(self):
        rows = [
            edge(1, "set", 9), edge(3, "set", 9, 0),
            edge(4, "notify", 33, 255), edge(5, "set", 9, -1),
            edge(6, "set", 9), edge(7, "read", 9), edge(9, "mapped", 48),
            edge(8, "coil", 48), edge(10, "notify", 33, 0),
            edge(11, "set", 10), edge(12, "read", 10), edge(300000, "coil", 46),
        ]
        early, good, late = list(presses(rows, {9: 48, 10: 46}))
        self.assertIsNone(early["enabled"])
        self.assertNotIn("coil", early)
        self.assertTrue(good["enabled"])
        self.assertEqual(good["mapped"]-good["start"], 4)
        self.assertFalse(late["enabled"])
        self.assertNotIn("coil", late)

    def test_video_restart(self):
        def event(op, t, pid=1):
            return dict(op=op, time_us=t, host_us=t, latency_us=t, pipeline=pid)
        a, b = videos([event("play", 0), event("picture", 1000), event("replace", 1500),
                       event("play", 2000), event("picture", 3000, 2), event("picture", 4000),
                       event("decoded", 4200), event("first", 5000), event("first", 6000, 2)])
        self.assertEqual((a["fetch"], a["worker"], a["after fetch"]), (4, 4.2, 1))
        self.assertEqual(b["after fetch"], 3)
        self.assertNotIn("worker", b)

    def test_truncated(self):
        with tempfile.TemporaryDirectory() as directory:
            f = Path(directory) / "trace.csv"
            for footer in ("", "# dropped=1"):
                f.write_text("time_us,stage,number,state\n1,read,9,1\n" + footer)
                with self.assertRaises(ValueError):
                    trace(f)


if __name__ == "__main__":
    unittest.main()
