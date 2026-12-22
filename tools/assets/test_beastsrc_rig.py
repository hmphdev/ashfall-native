"""CPU-only check of the CC0 quadruped joint -> rig-part mapping.

The IK-rigged Quaternius sources (wolf, deer, horse) skin their hooves to foot IK
helpers named FF.*, FFB.*, IKFrontLeg.* and IKBackLeg.*. They must map to foot
parts, not fall through to the tail: otherwise the hooves ride the tail bone and
swing off the legs whenever the tail is posed.

Run: python3 tools/assets/test_beastsrc_rig.py
"""
import unittest

import beastsrc


class BeastRigTest(unittest.TestCase):
    def test_foot_ik_helpers_are_foot_parts(self):
        joints = ["Tail1", "Tail7", "PoleTarget.L", "IKBackLeg.L", "FFB.L",
                  "IKFrontLeg.L", "FF.L", "IKBackLeg.R", "FFB.R",
                  "IKFrontLeg.R", "FF.R"]
        parts = beastsrc.joint_parts(joints)
        got = [beastsrc.PARTS[p][0] for p in parts]
        self.assertEqual(got, ["tail", "tail", "tail", "footBL", "footBL",
                               "footFL", "footFL", "footBR", "footBR",
                               "footFR", "footFR"])

    def test_real_foot_bones_still_win(self):
        parts = beastsrc.joint_parts(["FrontFoot.L", "BackFoot.R", "Foot.L"])
        self.assertEqual([beastsrc.PARTS[p][0] for p in parts],
                         ["footFL", "footBR", "footBL"])


if __name__ == "__main__":
    unittest.main()
