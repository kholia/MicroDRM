import sys
from pathlib import Path
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from profile_cpu import Snapshot, EXCLUSIVE, analyze, parse_log


def snap(time, amount):
    return Snapshot({name: {"calls": amount, "kcycles": amount * (10 if name == "input" else 1), "kmax": 100}
                     for name in EXCLUSIVE}, host_time=time)


class CpuProfileTest(unittest.TestCase):
    def test_interval_and_nested_not_double_counted(self):
        a, b = snap(1, 100), snap(3, 200)
        a.stages["xhe-codec"] = {"calls": 0, "kcycles": 0, "kmax": 0}
        b.stages["xhe-codec"] = {"calls": 10, "kcycles": 99999, "kmax": 100}
        result = analyze(a, b, 1_000_000)
        self.assertAlmostEqual(result["io_inclusive_percent"], 110)
        self.assertAlmostEqual(result["compute_lower_percent"], 55)
        self.assertIsNone(result["wait_adjusted_percent"])
        self.assertEqual(result["stages"]["input"]["calls"], 100)

    def test_measured_wait_subtracted(self):
        a, b = snap(1, 0), snap(3, 100)
        for name, count in (("rf-input-wait", 600), ("pcm-wait", 100)):
            a.stages[name] = {"calls": 0, "kcycles": 0, "kmax": 0}
            b.stages[name] = {"calls": 1, "kcycles": count, "kmax": count}
        result = analyze(a, b, 1_000_000)
        self.assertAlmostEqual(result["wait_adjusted_percent"], 75)

    def test_reset_rejected(self):
        with self.assertRaisesRegex(ValueError, "reset"):
            analyze(snap(1, 200), snap(2, 10))

    def test_pcm_underruns_count_only_the_measured_interval(self):
        a, b = snap(1, 0), snap(3, 100)
        a.status = {"iqr": "1", "aov": "2", "pcm": "4000/2/2/6/0/0"}
        b.status = {"iqr": "1", "aov": "3", "pcm": "8000/4/4/9/0/0"}
        self.assertEqual(analyze(a, b)["counter_deltas"],
                         {"iqr": 0, "aov": 1, "pcm_underruns": 3})
        b.status["pcm"] = "8000/4/4/0/0/0"
        with self.assertRaisesRegex(ValueError, "restarted"):
            analyze(a, b)
        b.status.pop("pcm")
        self.assertEqual(analyze(a, b)["counter_deltas"], {"iqr": 0, "aov": 1})

    def test_single_snapshot_has_no_cpu_percentage(self):
        result = analyze(None, snap(1, 100))
        self.assertIsNone(result["io_inclusive_percent"])

    def test_adc_clock_metadata_and_counter_wrap(self):
        a, b = snap(1, 0), snap(100, 100)
        meta = {"core_hz": "2000000", "bank_samples": "800", "sample_rate_hz": "2000000"}
        a.meta = dict(meta, adc_blocks=str(0xfffffffe))
        b.meta = dict(meta, adc_blocks="4998")
        result = analyze(a, b)
        self.assertAlmostEqual(result["elapsed_seconds"], 2)
        self.assertAlmostEqual(result["io_inclusive_percent"], 55)
        self.assertEqual(result["clock_source"], "ADC sample clock")

    def test_partial_snapshot_rejected(self):
        a, b = snap(1, 0), snap(2, 100)
        del a.stages["ofdm-fft"]
        with self.assertRaisesRegex(ValueError, "stage sets"):
            analyze(a, b)

    def test_log_snapshots_have_their_own_time(self):
        text = "PROFILE_HOST seconds=1\nPROFILE stage=input calls=2 kcycles=3 kmax=4\nPROFILE_HOST seconds=2\nPROFILE stage=input calls=5 kcycles=6 kmax=7\n"
        a, b = parse_log(text)
        self.assertEqual((a.host_time, b.host_time), (1, 2))
        self.assertEqual(b.stages["input"]["calls"], 5)


if __name__ == "__main__":
    unittest.main()
