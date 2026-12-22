# Development

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

## Where things live

```
components/                ESPHome external components
  viv_core/                plain C++ logic, no ESPHome headers, unit-tested on a PC
                             controller.cpp runs the controller; zone_guard, lamp_check,
                             relay_check, output_stage, self_tune and buzzer_policy each own one
                             rule; zone_probes is one zone's probes: which are lost, and whether
                             the rest can stand in; zone_list and job_list are the page's lists (ids, rules),
                             probe_poll decides what to ask the probes; schedule, jobs, rlog,
                             watch_logic, watch_config, watch_sync and modbus_sniff serve the
                             other components
  viv_control/             the controller as an ESPHome component: entities in, hardware out,
                             probe_bus asks the probes through ESPHome's modbus
  viv_schedule/            the zone and job lists in flash (zones_glue, jobs_glue), the watcher's
                           settings and the link that sends them (watcher_glue, watcher_link), schedules,
                             history, SD logging, the web page and its API; ha_items.py and
                             ha_items.cpp: Home Assistant's per-zone and per-job entities, built
                             from the running controller's lists
    web/                   the page: index.html, style.css and ES modules
  viv_watcher/             the independent watcher
  viv_radio/               the watcher link over Wi-Fi, for when its wire is down
packages/                  ESPHome configuration
  viv-controller.yaml      the controller (all but name and network): what an instance imports
  viv-watcher.yaml         the watcher, likewise
  probe-readdress.yaml     the one-off probe re-addressing tool, likewise
  hardware/                the board, the probes' bus and the optional box fans
  controller/              the controller's entities: core, and one file per dimmer and
                           relay; vivarium.yaml lists how many of each, and what a new device
                           starts with (zones and jobs are kept on the device)
  standalone/              for the ESPHome command line: network, secrets template, device configs
docs/                      user documentation and the design and wiring drawings
tests/
  unit/                    doctest, CMake; sim.h is a simulated vivarium
  integration/             the controller on ESPHome's host platform, driven like Home Assistant
  web/                     the page in Chromium against mock_device.py
  python/                  tools/rlog2csv.py, and reading the lists for HA entities (ha_items.py)
  ci/                      dummy secrets for CI builds
tools/
  rlog2csv.py              decodes SD card logs on a PC
  dev/                     repository checks (no embedded languages, no compiler warnings)
  web-lint/                ESLint, Stylelint and html-validate for the page
```

Guidelines:

- **Controller decisions** go in `components/viv_core/` as plain C++. Add a doctest case in
  `tests/unit/` for each change. New delays go in `timing.h` (and the `timing:` list in
  `components/viv_control/__init__.py`) so the tests can shorten them.
- **Entities** are declared in `packages/controller/`; `viv_control.cpp` reads and publishes them.
- **No language embedded in another:** no C++ lambdas in YAML, no HTML, CSS or JSON written as
  strings in C++ (JSON is built with ArduinoJson), no HTML strings in JavaScript (the page builds
  elements with `dom.js`'s `h()`), no inline styles or scripts. `tools/dev/check_no_embedded_code.py`
  enforces it.

## Checks

Everything below runs in CI on every push and pull request (`.github/workflows/ci.yml`).

| Check | Run it locally |
|---|---|
| Formatting and lint (clang-format, ruff, Python cognitive complexity of 15 at most via complexipy, yamllint, no embedded languages, no secrets) | `pip install pre-commit && pre-commit run --all-files` (`pre-commit install` runs it on every commit) |
| Page lint (ESLint with SonarSource's own SonarJS rules, Stylelint, html-validate) | `cd tools/web-lint && npm ci && npm run lint` |
| C++ static analysis (clang-tidy, including SonarQube's cognitive-complexity rule S3776, held to 15 per function rather than Sonar's looser C++ default of 25) | `cmake -S tests/unit -B build/unit -DCMAKE_EXPORT_COMPILE_COMMANDS=ON` then `clang-tidy -p build/unit components/viv_core/*.cpp` |
| Unit tests, with coverage and sanitisers | `cmake -S tests/unit -B build/unit -DVIV_COVERAGE=ON -DVIV_SANITIZE=ON && cmake --build build/unit && build/unit/unit_tests` |
| Config validation and firmware builds | `cp tests/ci/ci-secrets.yaml packages/standalone/secrets.yaml` (dummy values), then `esphome compile packages/standalone/viv-controller.yaml` (and `viv-watcher.yaml`, `probe-readdress.yaml`) |
| End-to-end on the host platform | `esphome compile tests/integration/host.yaml && pytest tests/integration` |
| Page in a browser | `pip install playwright pytest pytest-xdist && playwright install chromium && pytest tests/web -n auto` (`python tests/web/mock_device.py` serves the page against a fake device while you work on it) |
| Log tool | `pytest tests/python` |

Cognitive complexity is held to 15 per function in every language: C++ (clang-tidy), Python
(complexipy) and JavaScript (SonarJS). CI's clang-tidy covers `viv_core` only: the ESPHome glue
(`viv_control`, `viv_schedule`, `viv_watcher`) needs ESP-IDF headers that a PC build doesn't have,
so check it by hand when changing it, against the host build's source tree.

`.github/workflows/sonar.yml` runs SonarQube analysis and its quality gate once the repository
has `SONAR_TOKEN` and `SONAR_HOST_URL` secrets; until then it does nothing.

## Messages in a build's output

A firmware build prints a lot of notes and warnings. Our own code has none, and CI fails if that
changes: `tools/dev/check_build_warnings.py` looks for compiler warnings in `components/viv_*` in
every firmware and end-to-end build. The rest come from ESPHome, ESP-IDF and CMake. They're harmless,
and they're left showing, since hiding them could hide a real one:

| Message | Where it's from |
|---|---|
| `NOTE: …/Kconfig: … has user-set value n … but is not visible (disabled dependency)`, for about a dozen options (`LWIP_IPV6_AUTOCONFIG`, `MBEDTLS_…`, `MDNS_PREDEF_NETIF_ETH`, `ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1` on the watcher) | ESPHome turns options off to save space, and ESP-IDF points out that each belongs to something that's already off. Off either way |
| `NOTE: … ESP_INT_WDT_TIMEOUT_MS: Kconfig default value: 300, sdkconfig default value: 800` | Two defaults in ESP-IDF differ, and it says which it used |
| `NOTE: Kconfig parser version`, `Kconfig defaults policy`, `Processing 6 dependencies`, `Dependencies lock doesn't exist`, `Updating lock file` | ESP-IDF saying what it's doing |
| `CMake Warning (author) … Policy CMP0225 is not set … ExternalProject_Add(bootloader)`, "for project developers" | ESP-IDF's own build files, with a newer CMake than they were written for |

One warning is meant for you: **"couldn't read the zones and jobs from …"** means the controller
didn't answer while its firmware was being built, so Home Assistant's per-zone and per-job entities
come from the last saved copy, or are left out if there isn't one ([interface.md](interface.md#home-assistant)).
