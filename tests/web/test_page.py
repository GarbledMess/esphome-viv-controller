"""Browser tests of the /schedule page against the mock device (Playwright, Chromium)."""

from __future__ import annotations

from pathlib import Path

import pytest

from mock_device import serve

playwright = pytest.importorskip("playwright.sync_api")


@pytest.fixture(scope="module")
def mock():
    server, device = serve()
    yield f"http://127.0.0.1:{server.server_address[1]}", device
    server.shutdown()


@pytest.fixture(scope="module")
def browser():
    with playwright.sync_playwright() as p:
        b = p.chromium.launch()
        yield b
        b.close()


# Entities a device may not have (the box sensor is an add-on): the page asks, and a 404 is the
# answer it expects.
OPTIONAL_ENTITIES = ("/number/Box", "/switch/Box")


def console_error(m) -> bool:
    """A console error the test should fail on. A rejected job (400) and a missing optional entity
    (404) are expected replies; anything else, such as a missing module, isn't."""
    if m.type != "error":
        return False
    url = m.location.get("url", "")
    return "status of 400" not in m.text and not any(o in url for o in OPTIONAL_ENTITIES)


@pytest.fixture
def page(browser, mock):
    base, _ = mock
    pg = browser.new_page(viewport={"width": 1200, "height": 900})
    errors: list[str] = []
    pg.on("pageerror", lambda e: errors.append(str(e)))
    # A rejected job (400) is an expected reply; anything else, such as a missing module (404), isn't.
    pg.on("console", lambda m: errors.append(m.text) if console_error(m) else None)
    pg.goto(f"{base}/schedule")
    pg.wait_for_selector("#rows tr")
    yield pg
    assert errors == []
    pg.close()


def job_row(page, number: int):
    return page.locator("#jobs tr").nth(number - 1)


def go(page, view: str):
    """Opens one of the views from the header."""
    page.click(f".views a[data-view={view}]")
    page.wait_for_selector(f"main > section[data-view={view}]:not([hidden])")


def test_loads_zones_schedule_and_figures(page):
    assert page.locator("#tabs .zone-tile .name").all_inner_texts() == ["Hot end", "Cool end", "Basking"]
    assert page.locator("#tabs .zone-tile").first.get_attribute("aria-pressed") == "true"
    assert "30.1" in page.locator("#tabs .zone-tile").first.inner_text()
    assert page.locator("#rows tr").count() == 2
    assert page.locator("#kpis .lamp-row").count() == 4
    assert "40 %" in page.inner_text("#kpis")
    assert "Device time" in page.inner_text("#clock")
    assert page.locator("#outleg span").count() == 4


def test_schedule_edit_and_save(page, mock):
    _, device = mock
    page.click("#add")
    assert page.locator("#rows tr").count() == 3
    assert page.inner_text("#msg") == "Unsaved changes"
    page.click("#save")
    page.wait_for_function("document.querySelector('#msg').textContent === 'Saved'")
    path, fields = device.posts[-1]
    assert path == "/api/schedule"
    assert fields["zone"] == "1"
    assert fields["s"] == "07:30=34/ease-in/90;19:30=24/smooth/90;20:30=24/smooth/60"


def test_jobs_listed(page):
    go(page, "jobs")
    assert page.locator("#jobs tr").count() == 8
    assert job_row(page, 1).locator("td").nth(1).inner_text() == "Lights"
    assert "err" in job_row(page, 4).locator("td").nth(2).get_attribute("class")
    assert job_row(page, 5).locator("td").nth(1).inner_text() == "Unused"


def test_job_editor_reads_the_text(page):
    go(page, "jobs")
    job_row(page, 2).get_by_role("button", name="Edit").click()
    assert page.input_value("#jsrc") == "z1h"
    assert page.input_value("#jop") == "<"
    assert page.input_value("#jthr") == "08:00=70, 20:00=85"
    assert page.input_value("#jfor") == "45"
    assert page.input_value("#jforu") == "s"
    # Rebuilt in the editor's canonical order
    assert page.input_value("#jraw") == (
        "name=Fogger;run=when;for=45s;if=z1h<08:00=70,20:00=85;hys=5;rest=20;do=ha;entity=switch.viv1_fogger"
    )


def test_job_editor_builds_and_saves(page, mock):
    _, device = mock
    go(page, "jobs")
    job_row(page, 5).get_by_role("button", name="Edit").click()
    page.fill("#jn", "Watering")
    page.select_option("#jrun", "times")
    page.fill("#jat", "07:30, 19:00")
    page.fill("#jfor", "20")
    page.select_option("#jdo", "ha")
    page.fill("#jent", "switch.viv2_pump")
    assert page.input_value("#jraw") == "name=Watering;run=times;at=07:30,19:00;for=20s;do=ha;entity=switch.viv2_pump"
    page.click("#jsave")
    page.wait_for_function("document.querySelector('#jmsg').textContent === 'Saved'")
    assert device.posts[-1] == (
        "/api/jobs",
        {"i": "5", "def": "name=Watering;run=times;at=07:30,19:00;for=20s;do=ha;entity=switch.viv2_pump"},
    )


def test_job_rejected_shows_why(page):
    go(page, "jobs")
    job_row(page, 6).get_by_role("button", name="Edit").click()
    page.select_option("#jrun", "every")
    page.fill("#jevery", "30")
    page.click("#jsave")
    page.wait_for_selector("#jmsg .err")
    assert "needs for=" in page.inner_text("#jmsg")


def test_job_raw_text_fills_the_form(page):
    go(page, "jobs")
    job_row(page, 6).get_by_role("button", name="Edit").click()
    page.fill("#jraw", "name=Fan;run=when;if=z2d>2;hys=0.5;do=ha;entity=fan.viv2;start=fan.turn_on;data=percentage=60")
    assert page.input_value("#jsrc") == "z2d"
    assert page.input_value("#jstart") == "fan.turn_on"
    assert page.input_value("#jdata") == "percentage=60"
    assert page.is_visible("#lhys")


def test_long_term_and_search(page):
    page.wait_for_function("document.querySelector('#longmsg').textContent.includes('points')")
    page.select_option("#lr", "90")
    page.wait_for_function("document.querySelector('#longmsg').textContent.includes('days')")
    page.select_option("#qop", ">")
    page.fill("#qv", "20")
    page.click("#qgo")
    page.wait_for_function("document.querySelector('#qres').textContent.includes('newest first')")
    page.locator("#qres a").first.click()
    page.wait_for_function("document.querySelector('#longmsg').textContent.includes('Minute-by-minute')")
    assert page.is_visible("#lback")
    page.click("#lback")
    assert not page.is_visible("#lback")


def test_log_files_and_relays(page):
    go(page, "logs")
    page.wait_for_selector("#files a")
    assert "CSV" in page.inner_text("#files")
    assert page.locator("#relays tr").count() == 5


def test_dark_by_default_and_the_light_choice_is_remembered(page):
    assert page.evaluate("document.documentElement.dataset.theme") is None
    assert page.evaluate("getComputedStyle(document.documentElement).colorScheme") == "dark"
    page.click("#theme")
    assert page.evaluate("document.documentElement.dataset.theme") == "light"
    assert page.inner_text("#theme") == "Dark mode"
    page.reload()
    page.wait_for_selector("#rows tr")
    assert page.evaluate("document.documentElement.dataset.theme") == "light"
    page.click("#theme")  # back to dark for the other tests
    assert page.evaluate("document.documentElement.dataset.theme") is None


def test_explanations_are_tooltips(page):
    assert page.locator(".help").count() == 0  # explanations as tooltips, not paragraphs of help
    ramp = page.locator("th .tip", has_text="Ramp style")
    assert "ease-in" in ramp.get_attribute("data-tip").lower()
    ramp.focus()  # a tap or tab shows it, not only a mouse hover
    shown = page.evaluate("getComputedStyle(document.activeElement, '::after').content")
    assert "Ease-in" in shown


def test_job_editor_offers_what_the_controller_has(page):
    go(page, "jobs")
    job_row(page, 5).get_by_role("button", name="Edit").click()
    sources = page.eval_on_selector_all("#jsrc option", "o => o.map(x => x.value)")
    assert "z3t" in sources
    assert "z4t" not in sources
    assert "h4" in sources
    assert "job8" in sources
    targets = page.eval_on_selector_all("#jdo option", "o => o.map(x => x.value)")
    assert targets == ["aux1", "aux2", "aux3", "aux4", "ha", "sound"]


def test_copy_to_all_zones_checks_the_schedule_first(page, mock):
    _, device = mock
    posts = len(device.posts)
    page.click("#add")
    first = page.locator("#rows tr").first.locator("input[type=time]").input_value()
    page.locator("#rows tr").last.locator("input[type=time]").fill(first)
    page.locator("#rows tr").last.locator("input[type=time]").dispatch_event("change")
    page.once("dialog", lambda d: d.accept())
    page.click("#copy")
    page.wait_for_function("document.querySelector('#msg').textContent.includes('same time')")
    assert len(device.posts) == posts  # nothing sent


def test_self_test_schedule_picker(page, mock):
    _, device = mock
    go(page, "tests")
    page.wait_for_selector("#selftest:not([hidden])")
    assert page.input_value("#tmode") == "daily"
    assert page.input_value("#ttime") == "12:00"
    assert page.inner_text("#tdesc") == "Runs at 12:00 every day · cron 0 12 * * *"
    page.select_option("#tmode", "weekly")
    page.fill("#ttime", "03:30")
    page.click("label:has(#tday0)")
    page.click("label:has(#tday3)")
    assert page.is_checked("#tday0")
    assert page.inner_text("#tdesc") == "Runs at 03:30 on Wednesday, Sunday · cron 30 3 * * 0,3"
    page.click("#tsave")
    page.wait_for_function("document.querySelector('#tmsg').textContent === 'Saved'")
    assert device.posts[-1] == ("/api/selftest", {"s": "30 3 * * 0,3"})
    page.select_option("#tmode", "custom")
    assert page.input_value("#tcron") == "30 3 * * 0,3"
    page.fill("#tcron", "* 3 * * *")
    page.click("#tsave")
    page.wait_for_function("document.querySelector('#tmsg').textContent.startsWith('Not saved')")
    assert "single number" in page.inner_text("#tmsg")
    device.state["self_test"] = "0 12 * * *"


def test_self_test_schedule_reads_custom_text(page, mock):
    _, device = mock
    device.state["self_test"] = "0 12 1 * *"
    page.reload()
    go(page, "tests")
    page.wait_for_selector("#selftest:not([hidden])")
    assert page.input_value("#tmode") == "custom"
    assert page.input_value("#tcron") == "0 12 1 * *"
    device.state["self_test"] = "0 12 * * *"


def test_views_one_at_a_time_with_their_own_address(page):
    assert page.is_visible("section[data-view=zones]")
    assert not page.is_visible("section[data-view=jobs]")
    go(page, "tests")
    assert page.url.endswith("#tests")
    assert page.locator(".views a[aria-current=page]").inner_text() == "Tests"
    assert not page.is_visible("section[data-view=zones]")
    page.reload()
    page.wait_for_selector("section[data-view=tests]:not([hidden])")  # the address keeps the view
    go(page, "zones")


def test_status_shows_ok_alarms_and_a_scram_with_its_reset(page, mock):
    _, device = mock
    page.wait_for_function("document.querySelector('#status').textContent === 'All OK'")
    assert not page.is_visible("#banner")
    device.entities[("text_sensor", "Alarms")]["value"] = "Clock battery; Heater 2 gives no heat"
    device.entities[("binary_sensor", "SCRAM tripped")]["value"] = True
    device.entities[("text_sensor", "SCRAM reason")]["value"] = "Zone 1 over-temperature (52.3 C)"
    page.reload()
    page.wait_for_selector("#banner:not([hidden])")
    assert page.inner_text("#status") == "SCRAM tripped"
    assert "52.3" in page.inner_text("#bannertext")
    page.click("#bannerreset")
    page.wait_for_function("() => true")
    assert ("/button/SCRAM%20reset/press", {}) in device.posts
    device.entities[("binary_sensor", "SCRAM tripped")]["value"] = False
    page.reload()
    page.wait_for_function("document.querySelector('#status').textContent === '2 alarms'")
    device.entities[("text_sensor", "Alarms")]["value"] = ""


def saved_says(page, card: str, text: str):
    """Waits for a setting in `card` to report `text` beside it."""
    page.wait_for_function(
        "([card, text]) => [...document.querySelectorAll(card + ' .saved')].some(s => s.textContent === text)",
        arg=[card, text],
    )


def test_tests_view_explains_each_check_and_saves_its_settings(page, mock):
    _, device = mock
    go(page, "tests")
    page.wait_for_selector("#test-lamp .setting:not([hidden])")
    titles = page.locator("#testcards .card:not([hidden]) h3").all_inner_texts()
    assert titles == [
        "Relay self-test",
        "Manual relay test",
        "Welded SCRAM relay",
        "Lamp check",
        "Stuck-on dimmer channel",
        "Stuck probe",
        "Lost probe",
        "Clock battery",
        "Independent watcher",
    ]  # no box sensor on this device, so no box card
    assert all(page.locator("#testcards .card:not([hidden]) .what").all_inner_texts())
    watch = page.get_by_label("Watch a lamp at full power for")
    assert watch.input_value() == "20"
    assert watch.get_attribute("max") == "120"
    watch.fill("30")
    watch.press("Enter")
    saved_says(page, "#test-lamp", "Saved")
    assert ("/number/Lamp%20check%3A%20full%20power%20for/set", {"value": "30"}) in device.posts
    assert device.entities[("number", "Lamp check: full power for")]["value"] == 30
    watch.fill("500")
    watch.press("Enter")
    saved_says(page, "#test-lamp", "5–120")
    page.get_by_label("Check the lamps").uncheck()
    page.wait_for_function("document.querySelector('#test-lamp .chip').textContent === 'Off'")
    assert watch.is_disabled()
    page.get_by_label("Check the lamps").check()
    assert not watch.is_disabled()
    page.get_by_label("If it welds").select_option("Stop heating and aux, raise an alarm")
    saved_says(page, "#test-weld", "Saved")
    assert device.entities[("select", "Welded SCRAM relay")]["value"] == "Stop heating and aux, raise an alarm"
    device.entities[("select", "Welded SCRAM relay")]["value"] = "Keep heating, raise an alarm"
    device.entities[("number", "Lamp check: full power for")]["value"] = 20


def test_manual_relay_test_holds_the_relay_and_shows_it_live(page, mock):
    _, device = mock
    go(page, "tests")
    page.wait_for_function("document.querySelector('#test-relay output') && "
                           "document.querySelector('#test-relay output').textContent === 'Closed'")
    assert "100 pulses a second" in page.inner_text("#test-relay")
    page.get_by_label("SCRAM relay").select_option("Hold SCRAM relay open")
    saved_says(page, "#test-relay", "Saved")
    assert device.entities[("select", "Manual relay test")]["value"] == "Hold SCRAM relay open"
    # What the device does next: the readings follow within a couple of seconds.
    device.entities[("binary_sensor", "Heater power (SCRAM closed)")]["value"] = False
    device.entities[("sensor", "Dimmer mains (zero-cross)")]["value"] = 0
    page.wait_for_function("[...document.querySelectorAll('#test-relay output')].map(o => o.textContent)"
                           ".join('|') === 'Open|0 pulses a second'", timeout=5000)
    device.entities[("select", "Manual relay test")]["value"] = "Automatic"
    device.entities[("binary_sensor", "Heater power (SCRAM closed)")]["value"] = True
    device.entities[("sensor", "Dimmer mains (zero-cross)")]["value"] = 100


def test_tests_view_shows_what_a_check_has_found(page, mock):
    _, device = mock
    device.entities[("text_sensor", "Alarms")]["value"] = "Heater 2 gives no heat; Zone 3 probe not reporting"
    device.entities[("binary_sensor", "Clock battery fault")]["value"] = True
    go(page, "tests")
    page.wait_for_function("document.querySelector('#test-lamp .chip').textContent === 'Found a fault'")
    page.wait_for_function("document.querySelector('#test-clock .chip').textContent === 'Found a fault'")
    page.wait_for_function("document.querySelector('#test-lost .chip').textContent === 'Found a fault'")
    assert page.inner_text("#test-runaway .chip") == "OK"
    device.entities[("text_sensor", "Alarms")]["value"] = ""
    device.entities[("binary_sensor", "Clock battery fault")]["value"] = False


# Checks every element against its card; kept in its own file (no JavaScript inside Python).
OVERFLOW_CHECK = (Path(__file__).parent / "overflow-check.js").read_text()


@pytest.mark.parametrize("width", [1440, 1000, 820, 600, 390, 320])
def test_nothing_spills_out_of_its_box(browser, mock, width):
    base, _ = mock
    pg = browser.new_page(viewport={"width": width, "height": 900})
    pg.goto(f"{base}/schedule")
    pg.wait_for_selector("#rows tr")
    problems = {}
    for view in ["zones", "jobs", "tests", "logs"]:
        go(pg, view)
        if view == "jobs":
            job_row(pg, 2).get_by_role("button", name="Edit").click()
        if view == "tests":
            pg.wait_for_selector("#test-lamp .setting:not([hidden])")
            pg.select_option("#tmode", "weekly")
        if view == "logs":
            pg.wait_for_selector("#files a")
        pg.wait_for_timeout(300)
        found = pg.evaluate(OVERFLOW_CHECK)
        if found:
            problems[view] = found
    pg.close()
    assert problems == {}
