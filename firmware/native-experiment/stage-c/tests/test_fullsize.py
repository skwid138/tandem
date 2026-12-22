"""The full-size fixtures (fixture.FULLSIZE): exact sizes, the same bytes every time, screens the
typewriter finishes inside a `sync`, a walkthrough the model can play, and the capacity fixture
left byte for byte as it was (baselines hold its hashes)."""

import hashlib
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import fixture  # noqa: E402


class Capacity(unittest.TestCase):
    def test_the_capacity_fixture_is_unchanged(self):
        files = fixture.files()
        self.assertEqual(hashlib.sha256(files["r1.toml"].encode()).hexdigest(),
                         "9becd2061db00136e349da250d78ec29af05f4634b6a8c4de3d8f8859245ed81")
        self.assertEqual(hashlib.sha256(files["r2.toml"].encode()).hexdigest(),
                         "256aa40405ce0f16bc74c896c7584a6d3710c5a1af43ee057e89a72a7605a85b")
        self.assertEqual(hashlib.sha256(files["adventure.toml"].encode()).hexdigest(),
                         "5954aeda37de918756e6d4b4e374b649423c4170e6a9cdb164c8cb3674640eb9")


class FullSize(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gen = {adv: fixture.fullsize(adv) for adv in fixture.FULLSIZE}

    def test_exact_sizes_and_the_toml_limit(self):
        for adv, g in self.gen.items():
            for role, shape in fixture.FULLSIZE[adv]["roles"].items():
                self.assertEqual(len(g["files"][f"{role}.toml"].encode()), shape["toml"], (adv, role))
        for role in ("r1", "r2"):
            self.assertLessEqual(fixture.FULLSIZE["fullsize_24k"]["roles"][role]["toml"], fixture.TOML_LIMIT)
        self.assertGreater(fixture.FULLSIZE["fullsize_32k"]["roles"]["r1"]["toml"], fixture.TOML_LIMIT)

    def test_the_same_bytes_every_time(self):
        for adv, g in self.gen.items():
            self.assertEqual(fixture.fullsize(adv)["files"], g["files"])

    def test_the_shape(self):
        r1 = self.gen["fullsize_24k"]["roles"]["r1"]
        self.assertEqual((r1["scenes"], r1["items"]), (10, 7))
        self.assertGreaterEqual(r1["flags"], 13)
        self.assertGreaterEqual(r1["prompts"], 9)
        self.assertGreaterEqual(r1["walk_steps"], 50)
        self.assertGreaterEqual(len(r1["saves"]), 30)
        self.assertTrue(r1["end"]["items"], "the final save holds items")
        text = self.gen["fullsize_24k"]["files"]["r1.toml"]
        for key in ("show_if = ", "give = ", "take = ", "clear = ", "set = ", "prompt = ", "clue = ", "has:", '"!'):
            self.assertIn(key, text)

    def test_every_screen_finishes_inside_a_sync(self):
        # The model's own scenes: rebuild them as fullsize() does and check every revealed screen.
        for adv in fixture.FULLSIZE:
            spec = fixture.FULLSIZE[adv]
            names = sorted(spec["roles"])
            seeds = {r: fixture.FULLSIZE_SEED + 100 * sorted(fixture.FULLSIZE).index(adv) + k for k, r in enumerate(names)}
            answers = {r: fixture.answers_for(seeds[r], spec["roles"][r]["scenes"]) for r in names}
            for role in names:
                other = names[1 - names.index(role)]
                others = [fixture.scene_id(j) for j in range(spec["roles"][other]["scenes"])]
                _, scenes, _, _ = fixture.shaped_role_toml(adv, role, spec["roles"][role], seeds[role], answers[role],
                                                           answers[other], other, others)
                for s in scenes:
                    self.assertLessEqual(s.reveal_chars(), fixture.REVEAL_CAP, (adv, role, s.sid))
                    for a in s.actions:
                        self.assertLessEqual(len(a.text), fixture.REVEAL_CAP)
                        self.assertLessEqual(len(a.label), 36)
                    self.assertLessEqual(len(s.title), 38)

    def test_the_walkthrough_ends_where_the_model_does(self):
        for adv, g in self.gen.items():
            for role, r in g["roles"].items():
                self.assertEqual(r["points"][-1]["cmd"], len(r["commands"]))
                self.assertEqual(r["points"][-1]["scene"], r["end"]["scene"])
                self.assertIn(f"end_scene = \"{r['end']['scene']}\"", g["files"]["walkthrough.toml"])

    def test_the_model_refuses_a_walkthrough_it_cant_play(self):
        adv = "fullsize_24k"
        spec = fixture.FULLSIZE[adv]
        seeds = {"r1": fixture.FULLSIZE_SEED, "r2": fixture.FULLSIZE_SEED + 1}
        answers = {r: fixture.answers_for(seeds[r], spec["roles"][r]["scenes"]) for r in ("r1", "r2")}
        _, scenes, items, used_in = fixture.shaped_role_toml(adv, "r1", spec["roles"]["r1"], seeds["r1"], answers["r1"],
                                                             answers["r2"], "r2",
                                                             [fixture.scene_id(j) for j in range(9)])
        steps = fixture.walk(scenes, used_in)
        go = next(i for i, s in enumerate(steps) if s[0] == "choose" and s[1].startswith("Go on"))
        # Going on before the dial is solved: the lock holds, so the model can't play it.
        early = steps[:1] + [steps[go]] + steps[1:]
        with self.assertRaises(ValueError):
            fixture.play(scenes, items, early)
        # A hidden check of a visible action fails too.
        with self.assertRaises(ValueError):
            fixture.play(scenes, items, [("hidden", steps[0][1], None, False)] + steps)

    def test_written_folders(self):
        with tempfile.TemporaryDirectory() as d:
            summary = fixture.write_fullsize(d)
            self.assertEqual(sorted(os.listdir(d)), sorted(fixture.FULLSIZE))
            for adv in fixture.FULLSIZE:
                self.assertEqual(sorted(os.listdir(os.path.join(d, adv))),
                                 ["adventure.toml", "r1.toml", "r2.toml", "walkthrough.toml"])
                self.assertEqual(sorted(summary[adv]), ["r1", "r2"])


if __name__ == "__main__":
    unittest.main()
