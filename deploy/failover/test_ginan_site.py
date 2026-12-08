import unittest

from ginan_site import SiteAuthority


class SiteTests(unittest.TestCase):
    def test_authority_requires_current_role_generation_and_exclusive_writer(self):
        status = {"role": "active", "authority_revoked": False, "generation": 8}
        authority = SiteAuthority(lambda: status, lambda: True, 8)
        self.assertTrue(authority())
        self.assertFalse(SiteAuthority(lambda: status, lambda: False, 8)())
        for field, value in (("role", "standby"), ("authority_revoked", True),
                             ("generation", 9), ("generation", "8")):
            original = status[field]
            status[field] = value
            self.assertFalse(authority())
            status[field] = original
