"""Bind prepared Ginan data and the active Hub generation to an installation."""
from controller import Refused


class SiteAuthority:
    def __init__(self, status, exclusive_writer, generation):
        if type(generation) is not int or generation < 1:
            raise Refused("explicit Hub generation required")
        self.status = status
        self.exclusive_writer = exclusive_writer
        self.generation = generation

    def __call__(self):
        try:
            if self.exclusive_writer() is not True:
                return False
            report = self.status()
            return (report.get("role") == "active"
                    and report.get("authority_revoked") is False
                    and type(report.get("generation")) is int
                    and report["generation"] == self.generation)
        except (OSError, ValueError, AttributeError, Refused):
            return False


def prepare_pair(primary, standby, generation, configuration, stream_label,
                 products, products_sha256):
    """Prepare adjacent cold generations from the same registered inputs."""
    if primary is standby or primary.slot.worker == standby.slot.worker:
        raise Refused("distinct registered workers required")
    first = primary.prepare(
        generation, configuration, stream_label, products, products_sha256
    )
    second = standby.prepare(
        generation + 1, configuration, stream_label, products, products_sha256
    )
    if (first.get("ready") is not True or second.get("ready") is not True
            or first.get("configuration_sha256") != second.get("configuration_sha256")
            or any(report.get("products_sha256") != products_sha256
                   for report in (first, second))):
        raise Refused("prepared worker inputs disagree")
    return first["configuration_sha256"], products_sha256
