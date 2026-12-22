# Development

## Where things live

```
components/                ESPHome external components
  viv_core/                plain C++ logic, no ESPHome headers, unit-tested on a PC
                             controller.cpp runs the controller; zone_guard, lamp_check,
                             relay_check, output_stage, self_tune and buzzer_policy each own one
                             rule; zone_list and job_list are the page's lists (ids, rules),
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
  controller/              the controller's entities: core, and one file per heater and aux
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
  dev/                     repository checks (no embedded languages)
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
