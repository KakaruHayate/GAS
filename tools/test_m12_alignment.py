# SPDX-License-Identifier: MPL-2.0
"""Small synthetic regressions for the offline M1.2 alignment contract."""
import unittest

from m12_alignment import check_spans, group_tsv, score_groups


def fixture(kinds=(2, 3), tokens=("zh_wei4", "zh_wei4")):
    score = dict(text="为 为", phoneme=" ".join(tokens), note_type=" ".join(map(str, kinds)),
                 duration="0.1 0.2", note_pitch="60 64")
    count = kinds.count(2)
    phrase = dict(id=1, note_count=2, group_count=count, words=["为"] * count,
                  beats_s=[i / 10 for i, k in enumerate(kinds) if k == 2], start_s=0, end_s=.3)
    return score, phrase, ["w", "ui", "w", "ui"], [1, 1, 2, 2]


class GroupTests(unittest.TestCase):
    def test_sustain_preserves_pitch_and_timing(self):
        data = score_groups(*fixture())
        self.assertEqual(data["owners"], [1, 1])
        head, = data["groups"]
        child, = head["continuations"]
        self.assertEqual((child["index"], child["pitch"], child["beat_ms"], child["duration_ms"]),
                         (1, 64, 100, 200))

    def test_same_word_two_attacks(self):
        data = score_groups(*fixture((2, 2)))
        self.assertEqual(data["owners"], [1, 1, 2, 2])
        self.assertEqual([g["beat_ms"] for g in data["groups"]], [0, 100])

    def test_tone_variant_recorded_without_mutating_score(self):
        case = fixture(tokens=("zh_wei4", "zh_wei2"))
        data = score_groups(*case)
        self.assertEqual(data["variants"], [dict(index=1, parent="zh_wei4", token="zh_wei2")])
        self.assertEqual(case[0]["phoneme"], "zh_wei4 zh_wei2")

    def test_unrelated_continuation(self):
        for changed in ("word", "phone", "syllable", "first"):
            score, phrase, phones, ids = fixture()
            if changed == "word":
                score["text"] = "为 围"
            if changed == "phone":
                phones[-1] = "en"
            if changed == "syllable":
                score["phoneme"] = "zh_wei4 zh_wen2"
            if changed == "first":
                score["note_type"] = "3 2"
            with self.subTest(changed=changed), self.assertRaisesRegex(ValueError, "invalid continuation"):
                score_groups(score, phrase, phones, ids)

    def test_consecutive_rests_break_sustain(self):
        score, phrase, _, _ = fixture((2, 2))
        score.update(text="为 <SP> <SP> 为", phoneme="zh_wei4 <SP> <SP> zh_wei4",
                     note_type="2 1 1 2", note_pitch="60 0 0 64", duration=".1 .05 .05 .1")
        phrase["beats_s"] = [0, .2]
        labels, ids = ["w", "ui", "SP", "SP", "w", "ui"], [1, 1, 0, 0, 2, 2]
        self.assertEqual(score_groups(score, phrase, labels, ids)["owners"], ids)
        score["note_type"] = "2 1 1 3"
        with self.assertRaisesRegex(ValueError, "invalid continuation"):
            score_groups(score, phrase, labels, ids)

    def test_missing_phone_and_wrong_beat(self):
        score, phrase, labels, ids = fixture()
        with self.assertRaises(ValueError):
            score_groups(score, phrase, labels[:2], ids[:2])
        phrase["beats_s"] = [.001]
        with self.assertRaisesRegex(ValueError, "beats disagree"):
            score_groups(score, phrase, labels, ids)

    def test_zero_initial_and_bad_spans(self):
        layout = dict(phones=["ou"], owners=[1], groups=[dict(phones=["ou"], beat_ms=120)])
        token = dict(label="ou", index=0, group=1, source_group=1, zero_width=False, onset=.1, offset=.3)
        diag = dict(audio=dict(samples=9600, input_sample_rate=24000, analysis_sample_rate=48000, hop_size=480),
                    tokens=[token], groups=[dict(group=1, source_group=1, phones="ou", zero_width=False)])
        def check():
            return check_spans(diag, layout, 24000, 9600, "test")
        self.assertEqual(group_tsv(check()), "0.100000000\t0.100000000\t0.120000000\tou\n")
        for bad in ([], [dict(token, zero_width=True)], [dict(token, group=2)],
                    [dict(token, offset=.1)], [dict(token, onset=-.01)], [dict(token, label="an")]):
            diag["tokens"] = bad
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                check()


if __name__ == "__main__":
    unittest.main()
