import pytest

from harness import binary, start_device


@pytest.fixture(scope="module")
def device(tmp_path_factory):
    """One host build per test module, with empty stored settings."""
    if not binary().exists():
        pytest.skip(f"host build not found at {binary()} (esphome compile tests/integration/host.yaml)")
    tmp = tmp_path_factory.mktemp("device")
    proc = start_device(tmp / "prefs", tmp / "device.log")
    yield tmp / "device.log"
    proc.terminate()
    proc.wait(timeout=10)
