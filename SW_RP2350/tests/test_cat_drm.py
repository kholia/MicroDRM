import unittest

from SW_RP2350 import cat_drm


class CatLink:
    def __init__(self, *replies):
        self.replies = iter(replies)
        self.commands = []

    def write(self, data):
        self.commands.append(data)

    def read_until(self, _separator, _limit):
        return next(self.replies)


class TuneTests(unittest.TestCase):
    def test_checks_tuned_state_after_a_lost_ack_without_retuning(self):
        for delayed_ack in ((), (b"OK\r\n",)):
            with self.subTest(delayed_ack=delayed_ack):
                link = CatLink(b"", *delayed_ack, b"DRM B 1000000 1 DecDRM Test\r\n")
                self.assertEqual(cat_drm.tune_drm(link, "B", 1_000_000), (True, "DecDRM Test"))
                self.assertEqual(link.commands, [b"DRM B 1000000\r", b"DRM\r"])

    def test_does_not_report_success_if_the_tune_cannot_be_verified(self):
        link = CatLink(b"", b"DRM B 792000 1 Other station\r\n")
        with self.assertRaisesRegex(RuntimeError, "could not verify tuning"):
            cat_drm.tune_drm(link, "B", 1_000_000)
        self.assertEqual(link.commands, [b"DRM B 1000000\r", b"DRM\r"])

    def test_propagates_an_explicit_rejection(self):
        link = CatLink(b"ERR PSRAM\r\n")
        with self.assertRaisesRegex(RuntimeError, "could not use its PSRAM"):
            cat_drm.tune_drm(link, "B", 1_000_000)
        self.assertEqual(link.commands, [b"DRM B 1000000\r"])
