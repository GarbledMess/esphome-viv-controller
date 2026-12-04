"""Browser tests of the /schedule page against the mock device (Playwright, Chromium)."""

from __future__ import annotations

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


@pytest.fixture
def page(browser, mock):
    base, _ = mock
    pg = browser.new_page(viewport={"width": 1200, "height": 900})
    errors: list[str] = []
    pg.on("pageerror", lambda e: errors.append(str(e)))
    # A rejected job (400) is an expected reply; anything else, such as a missing module (404), isn't.
    pg.on("console", lambda m: errors.append(m.text) if m.type == "error" and "status of 400" not in m.text else None)
    pg.goto(f"{base}/schedule")
    pg.wait_for_selector("#rows tr")
    yield pg
    assert errors == []
    pg.close()


def job_row(page, number: int):
    return page.locator("#jobs tr").nth(number - 1)


def test_loads_zones_schedule_and_figures(page):
    assert page.locator("#tabs button").all_inner_texts() == ["Hot end", "Cool end", "Basking"]
    assert page.locator("#rows tr").count() == 2
    assert "30.1 °C" in page.inner_text("#kpis")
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
    assert page.locator("#jobs tr").count() == 8
    assert job_row(page, 1).locator("td").nth(1).inner_text() == "Lights"
    assert "err" in job_row(page, 4).locator("td").nth(2).get_attribute("class")
    assert job_row(page, 5).locator("td").nth(1).inner_text() == "Unused"


def test_job_editor_reads_the_text(page):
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
    job_row(page, 6).get_by_role("button", name="Edit").click()
    page.select_option("#jrun", "every")
    page.fill("#jevery", "30")
    page.click("#jsave")
    page.wait_for_selector("#jmsg .err")
    assert "needs for=" in page.inner_text("#jmsg")


def test_job_raw_text_fills_the_form(page):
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
    assert page.locator(".help").count() == 0
    ramp = page.locator("th .tip", has_text="Ramp style")
    assert "ease-in" in ramp.get_attribute("data-tip").lower()
    ramp.focus()  # a tap or tab shows it, not only a mouse hover
    shown = page.evaluate("getComputedStyle(document.activeElement, '::after').content")
    assert "Ease-in" in shown


def test_job_editor_offers_what_the_controller_has(page):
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
    page.wait_for_selector("#selftest:not([hidden])")
    assert page.input_value("#tmode") == "daily"
    assert page.input_value("#ttime") == "12:00"
    assert page.inner_text("#tdesc") == "Runs at 12:00 every day · cron 0 12 * * *"
    page.select_option("#tmode", "weekly")
    page.fill("#ttime", "03:30")
    page.check("#tday0")
    page.check("#tday3")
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
    page.wait_for_selector("#selftest:not([hidden])")
    assert page.input_value("#tmode") == "custom"
    assert page.input_value("#tcron") == "0 12 1 * *"
    device.state["self_test"] = "0 12 * * *"
