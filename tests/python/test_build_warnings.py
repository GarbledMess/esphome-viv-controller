"""tools/dev/check_build_warnings.py: which lines of a build's log are ours to fix."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "dev"))

import check_build_warnings as check

OURS = "src/esphome/components/viv_schedule/web_glue.cpp:12:5: warning: unused variable 'x' [-Wunused-variable]"
LOG = f"""
NOTE: /idf/components/mbedtls/Kconfig:809: MBEDTLS_SSL_RENEGOTIATION has user-set value n
CMake Warning (author) at ExternalProject.cmake:2688 (message):
src/esphome/components/rtttl/rtttl.cpp:40:2: warning: something in ESPHome's own code [-Wunused]
\x1b[01m\x1b[K{OURS}\x1b[m\x1b[K
[10/20] Building CXX object esphome/components/viv_core/controller.cpp.obj
{OURS}
"""


def test_only_our_own_warnings_count_and_each_once():
    assert check.our_warnings(LOG) == [OURS]


def test_the_exit_code_fails_a_build_with_one(tmp_path, capsys):
    clean, dirty = tmp_path / "clean.log", tmp_path / "dirty.log"
    clean.write_text(LOG.replace("viv_schedule", "sensor"), encoding="utf-8")
    dirty.write_text(LOG, encoding="utf-8")
    assert check.main([clean]) == 0
    assert check.main([clean, dirty]) == 1
    assert OURS in capsys.readouterr().out
