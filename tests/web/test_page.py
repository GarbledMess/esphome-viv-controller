"""Browser tests of the controller's page against the mock device (Playwright, Chromium)."""

from __future__ import annotations

from pathlib import Path
import re

import pytest

from mock_device import WEB, embedded_assets, finish_scan, initial_jobs, initial_zones, serve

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
    pg.goto(f"{base}/")
    pg.wait_for_selector("#tiles .zone-tile")
    yield pg
    assert errors == []
    pg.close()


def job_item(page, job_id: int):
    """Job `job_id`'s item in the jobs list."""
    return page.locator(f"#job-{job_id}")


def open_job(page, job_id: int):
    page.locator(f"#job-{job_id} .item-toggle").click()
    page.wait_for_selector(f"#job-{job_id}-body #jed:not([hidden])")


def add_job(page):
    """Opens a new job in the editor, at the top of the list."""
    page.click("#jadd")
    page.wait_for_selector("#job-new-body #jed:not([hidden])")


# Every file the page names: ES module imports, and src= / href= on its own paths.
REFERENCE = re.compile(
    r"""(?:from\s+|import\s*\(\s*)['"]\./([^'"]+)['"]"""  # an ES module import
    r"""|(?:src|href)=["'](/ui/[^"'#?]+)["']"""  # src= / href=
    r"""|url\(["']?(/ui/[^"')]+)"""  # CSS url()
)


def referenced_paths() -> set[str]:
    found = set()
    for f in WEB.iterdir():
        if f.suffix not in (".html", ".js", ".css"):
            continue
        for m in REFERENCE.finditer(f.read_text(encoding="utf-8")):
            found.add(f"/ui/{m.group(1)}" if m.group(1) else m.group(2) or m.group(3))
    return found


def test_firmware_embeds_every_file_the_page_loads():
    """The device serves only what __init__.py embeds; a file of another type would 404 there."""
    missing = referenced_paths() - embedded_assets().keys()
    assert not missing, f"not embedded in the firmware: {sorted(missing)}"


def test_device_address_opens_the_page_and_the_old_address_still_works(browser, mock):
    """The page is at the device's address (/); /schedule, its old address, redirects there."""
    base, _ = mock
    pg = browser.new_page()
    pg.goto(f"{base}/schedule#jobs")
    pg.wait_for_selector("section[data-view=jobs]:not([hidden])")
    assert pg.url == f"{base}/#jobs"
    assert pg.get_attribute("#devsettings", "href") == "/?entities=1"
    pg.close()


def go(page, view: str):
    """Opens one of the views from the header."""
    page.click(f".views a[data-tab={view}]")
    page.wait_for_selector(f"main > section[data-view={view}]:not([hidden])")


def visit(page, path: str, visible: str):
    """Goes to #path and waits for `visible` to show."""
    page.evaluate("p => { location.hash = p; }", path)
    page.wait_for_selector(visible)


def open_zone(page, n: int = 1, part: str = "schedule"):
    visit(page, f"zones/{n}/{part}", f"#zone-{n}-body #zp-{part}:not([hidden])")


def open_test(page, card: str):
    page.click(f"#{card} .item-toggle")
    page.wait_for_selector(f"#{card}-body:not([hidden])")


def test_loads_zones_schedule_and_figures(page):
    assert page.locator("#tiles .zone-tile .name").all_inner_texts() == ["Hot end", "Cool end", "Basking"]
    assert "30.1" in page.locator("#tiles .zone-tile").first.inner_text()
    assert page.locator("#kpis .lamp-row").count() == 4
    assert "40 %" in page.inner_text("#kpis")
    assert "Device time" in page.inner_text("#clock")
    page.locator("#tiles .zone-tile").first.click()  # a tile opens its zone
    page.wait_for_selector("#zone-1-body #rows tr")
    assert page.url.endswith("#zones/1")
    assert page.locator("#rows tr").count() == 2
    open_zone(page, 1, "history")
    assert page.locator("#outleg span").count() == 4


def test_schedule_edit_and_save(page, mock):
    _, device = mock
    open_zone(page)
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
    """The jobs, by name, each with what it does; no empty slots, no numbers."""
    go(page, "jobs")
    assert page.locator("#jobs > li").count() == 4
    assert page.locator("#jobs .item-name").all_inner_texts() == ["Lights", "Fogger", "Alert", "Job 5"]
    assert job_item(page, 1).locator(".item-sub").inner_text() == "08:00–20:00 · Relay 1"
    assert "Hot end humidity is below" in job_item(page, 2).locator(".item-sub").inner_text()
    assert "fault" in job_item(page, 5).locator(".chip").get_attribute("class")
    assert page.locator("#job-4").count() == 0
    assert "4 set up · room for 28 more" in page.inner_text("#jcount")
    assert page.get_attribute("#job-1 .item-toggle", "aria-expanded") == "false"


def test_jobs_open_one_at_a_time_and_close(page):
    go(page, "jobs")
    open_job(page, 2)
    assert page.get_attribute("#job-2 .item-toggle", "aria-expanded") == "true"
    open_job(page, 1)
    assert page.get_attribute("#job-2 .item-toggle", "aria-expanded") == "false"
    assert page.input_value("#jn") == "Lights"
    page.click("#job-1 .item-toggle")
    assert not page.is_visible("#jed")


def test_add_and_remove_a_job(page, mock):
    _, device = mock
    go(page, "jobs")
    add_job(page)
    assert page.inner_text("#jobs .item.open .item-name") == "New job"
    assert page.locator("#jobs > li").first.get_attribute("id") == "job-new"  # at the top
    assert page.is_disabled("#jadd")
    assert not page.is_visible("#jclear")  # nothing to remove until it's saved
    page.click("#jcancel")
    assert page.locator("#job-new").count() == 0
    page.on("dialog", lambda d: d.accept())
    open_job(page, 3)
    page.click("#jclear")
    page.wait_for_function("!document.querySelector('#job-3')")
    assert device.posts[-1] == ("/api/jobs", {"op": "remove", "id": "3"})
    assert page.locator("#jobs .item-name").all_inner_texts() == ["Lights", "Fogger", "Job 5"]
    device.jobs[:] = initial_jobs()
    device.state["ha"]["behind"] = False


def test_a_job_another_job_reads_is_not_removed(page, mock):
    _, device = mock
    follow = {"id": 9, "name": "Follow", "def": "name=Follow;run=when;if=job1;do=relay2", "en": True, "on": False}
    device.jobs.append(follow | {"status": "Idle"})
    page.reload()
    go(page, "jobs")
    page.on("dialog", lambda d: d.accept())
    open_job(page, 1)
    page.click("#jclear")
    page.wait_for_selector("#jmsg .err")
    assert page.inner_text("#jmsg") == "Follow uses it: change that job first"
    assert page.locator("#job-1").count() == 1
    device.jobs.pop()


def test_job_editor_reads_the_text(page):
    go(page, "jobs")
    open_job(page, 2)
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
    add_job(page)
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
        {"op": "add", "def": "name=Watering;run=times;at=07:30,19:00;for=20s;do=ha;entity=switch.viv2_pump", "en": "1"},
    )
    new_id = device.jobs[-1]["id"]
    page.wait_for_selector(f"#job-{new_id} .item-name:text('Watering')")
    device.jobs.pop()


def test_job_rejected_shows_why(page):
    go(page, "jobs")
    add_job(page)
    page.select_option("#jrun", "every")
    page.fill("#jevery", "30")
    page.click("#jsave")
    page.wait_for_selector("#jmsg .err")
    assert "needs for=" in page.inner_text("#jmsg")


def test_job_raw_text_fills_the_form(page):
    go(page, "jobs")
    add_job(page)
    page.fill("#jraw", "name=Fan;run=when;if=z2d>2;hys=0.5;do=ha;entity=fan.viv2;start=fan.turn_on;data=percentage=60")
    assert page.input_value("#jsrc") == "z2d"
    assert page.input_value("#jstart") == "fan.turn_on"
    assert page.input_value("#jdata") == "percentage=60"
    assert page.is_visible("#lhys")


def restore_zones(device):
    device.state["zones"] = initial_zones()
    device.state["ha"]["behind"] = False
    for i, heater in enumerate(device.state["heaters"], 1):
        heater["links"] = [i] if i <= 3 else []


def add_probe_by_address(page, picker: str, address: str):
    page.fill(f"{picker} input[type=number]", address)
    page.click(f"{picker} button:text-is('Add')")
    page.wait_for_selector(f"{picker} [data-probe='{address}']", state="attached")


def test_add_a_zone(page, mock):
    """A zone is added from the page: name and probes, checked before it's sent."""
    _, device = mock
    go(page, "zones")
    assert page.inner_text("#zcount") == "3 of 16"
    page.click("#zadd")
    assert page.is_visible("#znew")
    page.fill("#znname", "Hide")
    page.click("#znsave")
    assert page.inner_text("#znmsg") == "Choose at least one probe"
    offered = page.locator("#znprobes [data-probe]")
    assert not {"2", "3", "4"} & {offered.nth(i).get_attribute("data-probe") for i in range(offered.count())}
    page.fill("#znprobes input[type=number]", "3")
    page.click("#znprobes button:text-is('Add')")
    assert page.inner_text("#znprobes .msg.err") == "Probe 3 is already Cool end's"
    page.fill("#znprobes input[type=number]", "1")  # where new probes arrive: never a zone's
    page.click("#znprobes button:text-is('Add')")
    assert page.inner_text("#znprobes .msg.err") == "Probe addresses are 2 to 247"
    add_probe_by_address(page, "#znprobes", "5")
    add_probe_by_address(page, "#znprobes", "6")
    page.click("#znsave")
    page.wait_for_selector("#zone-4 .item-name:text('Hide')")
    assert device.posts[-1] == ("/api/zones", {"op": "add", "name": "Hide", "probes": "5,6", "min": "20", "max": "40"})
    page.wait_for_selector("#zone-4-body #zp-settings:not([hidden])")  # opened at its settings
    assert page.input_value("#zsname") == "Hide"
    assert page.inner_text("#zone-4 .chip") == "Probe not reporting"
    go(page, "dimmers")
    page.click("#dimmer-4 .item-toggle")
    page.wait_for_selector("#dimmer-4-body .links label:has-text('Hide')")  # can be linked at once
    restore_zones(device)


def test_change_a_zone(page, mock):
    _, device = mock
    open_zone(page, 2, "settings")
    page.wait_for_selector("#zsprobes [data-probe='3']", state="attached")
    assert page.is_checked("#zsprobes [data-probe='3']")
    assert not page.is_visible("#zsrules")  # one probe: nothing to choose
    page.fill("#zsname", "Cool side")
    page.fill("#zsmin", "21")
    page.fill("#zsmax", "21.5")
    page.click("#zssave")
    assert page.inner_text("#zsmsg") == "Max must be at least 1 °C above min"
    page.fill("#zsmax", "38")
    page.click("#zssave")
    page.wait_for_selector("#zone-2 .item-name:text('Cool side')")
    assert device.posts[-1] == (
        "/api/zones",
        {"op": "edit", "id": "2", "name": "Cool side", "probes": "3", "min": "21", "max": "38"}
        | {"heat_on": "hottest", "scram_on": "hottest", "lost": "stand_in", "gap": "5"},
    )
    restore_zones(device)


def test_a_zone_with_several_probes_and_how_it_uses_them(page, mock):
    _, device = mock
    open_zone(page, 1, "settings")
    page.wait_for_selector("#zsprobes [data-probe='2']", state="attached")
    add_probe_by_address(page, "#zsprobes", "8")
    assert page.is_visible("#zsrules")
    assert page.input_value("#zsheat") == "hottest"
    assert page.input_value("#zsscram") == "hottest"
    assert page.input_value("#zslost") == "stand_in"
    assert page.input_value("#zsgap") == "5"
    page.select_option("#zsheat", label="Only Probe 8")
    assert not page.is_visible("#zsscramwarn")
    page.select_option("#zsscram", "average")
    assert "one spot can overheat" in page.inner_text("#zsscramwarn")
    page.select_option("#zsscram", "hottest")
    page.select_option("#zslost", "stop")
    assert not page.is_visible("#lgap")  # nothing stands in, so the gap doesn't matter
    page.select_option("#zslost", "stand_in")
    page.fill("#zsgap", "7.5")
    page.click("#zssave")
    page.wait_for_selector("#zsmsg.ok")
    assert device.posts[-1] == (
        "/api/zones",
        {"op": "edit", "id": "1", "name": "Hot end", "probes": "2,8", "min": "20", "max": "42"}
        | {"heat_on": "8", "scram_on": "hottest", "lost": "stand_in", "gap": "7.5"},
    )
    zone = device.state["zones"][0]
    zone["probes"][0]["temp"] = None
    zone["standing_in"] = True
    page.reload()
    page.wait_for_selector("#zone-1 .chip:text('Carrying on without Probe 2')")
    visit(page, "zones/1/schedule", "#zreadings .ov-line")
    lines = page.locator("#zreadings .ov-line").all_text_contents()  # redrawn as it's read: no layout
    assert lines == ["Probe 2Not reporting", "Probe 830.1 °C · 60 % RH"]
    restore_zones(device)


def test_remove_a_zone_says_what_happens_to_its_dimmers(page, mock):
    _, device = mock
    open_zone(page, 1, "settings")
    said = []
    page.once("dialog", lambda d: (said.append(d.message), d.accept()))
    page.click("#zsremove")
    page.wait_for_function("!document.querySelector('#zone-1')")
    assert "Remove Hot end?" in said[0]
    assert "Lamp 1 heats it, and will stop at once" in said[0]
    assert "watcher" in said[0]
    assert device.posts[-1] == ("/api/zones", {"op": "remove", "id": "1"})
    assert page.url.endswith("#zones")
    assert page.locator("#zonelist .item-name").all_inner_texts() == ["Cool end", "Basking"]
    go(page, "dimmers")
    page.wait_for_selector("#dimmer-1 .item-sub:has-text('heats no zone')")
    restore_zones(device)


def test_home_assistant_behind_the_lists_says_so_quietly(page, mock):
    _, device = mock
    device.state["ha"]["behind"] = False
    page.reload()
    go(page, "zones")
    assert not page.is_visible("#zhanote")
    device.state["ha"]["behind"] = True  # a zone or job changed since the firmware was built
    page.reload()
    go(page, "zones")
    page.wait_for_selector("#zhanote:not([hidden])")
    assert "rebuild and install from ESPHome" in page.inner_text("#zhanote")
    go(page, "jobs")
    assert page.is_visible("#jhanote")
    device.state["ha"]["behind"] = False


def test_long_term_and_search(page):
    open_zone(page, 1, "history")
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


def test_each_probe_of_a_zone_with_several_has_its_own_line(page, mock):
    """In the last 24 hours and the long-term history, and by name in the search; with one probe, none."""
    _, device = mock
    zone = device.state["zones"][0]
    before = zone["probes"]
    zone["probes"] = [
        {**before[0], "address": 2, "name": "Basking spot"},
        {**before[0], "address": 8, "name": "", "temp": 27.6},
    ]
    go(page, "zones")
    page.wait_for_function("document.querySelector('#zonelist .item-sub').textContent.includes('2 probes')")
    open_zone(page, 1, "history")
    page.wait_for_function("document.querySelector('#histprobes').textContent === 'Basking spotProbe 8'")
    page.wait_for_function("document.querySelector('#longleg').textContent.includes('Basking spotProbe 8')")
    readings = page.locator("#qn option").all_inner_texts()
    assert "Basking spot temperature (probe 2)" in readings
    assert "Probe 8 humidity" in readings
    page.select_option("#lr", "90")
    page.wait_for_function("document.querySelector('#longleg').textContent.includes('Probe 8 max')")
    zone["probes"] = before
    open_zone(page, 2, "history")
    page.wait_for_function("document.querySelector('#histprobes').textContent === ''")


def test_log_files_and_relays(page):
    go(page, "logs")
    assert page.is_visible("#lp-events")  # events first
    page.click("#ltab-sd")
    page.wait_for_selector("#filedays a")
    assert page.url.endswith("#logs/sd")
    days = page.locator("#filedays tbody td:first-child").all_inner_texts()
    assert any(d.endswith("2026 (earlier part 1)") for d in days)
    assert "Before the clock was set" in days
    months = page.locator("#filemonths tbody td:first-child").all_inner_texts()
    assert months == ["December 2026", "November 2026", "Before the clock was set"]
    assert page.locator("#fileothers tbody td:first-child").all_inner_texts() == ["photo.jpg"]
    assert ".rlg" not in page.inner_text("#lp-sd")  # no file names to puzzle over
    assert page.locator("#filedays a").first.get_attribute("href").endswith(".rlg&fmt=csv")
    page.click("#ltab-relays")
    page.wait_for_selector("#lp-sd", state="hidden")
    assert page.locator("#relays tr").count() == 5


def test_dark_by_default_and_the_light_choice_is_remembered(page):
    assert page.evaluate("document.documentElement.dataset.theme") is None
    assert page.evaluate("getComputedStyle(document.documentElement).colorScheme") == "dark"
    page.click("#theme")
    assert page.evaluate("document.documentElement.dataset.theme") == "light"
    assert page.inner_text("#theme") == "Dark mode"
    page.reload()
    page.wait_for_selector("#tiles .zone-tile")
    assert page.evaluate("document.documentElement.dataset.theme") == "light"
    page.click("#theme")  # back to dark for the other tests
    assert page.evaluate("document.documentElement.dataset.theme") is None


def test_explanations_are_in_a_bubble_that_stays_on_the_screen(page):
    open_zone(page)
    ramp = page.locator("th:has-text('Ramp style') .q")
    ramp.hover()
    bubble = page.locator("#tipbubble")
    assert "Ease-in" in bubble.inner_text()
    page.keyboard.press("Escape")
    assert bubble.is_hidden()
    ramp.focus()  # a tap or tab shows it, not only a mouse hover
    assert bubble.is_visible()
    page.set_viewport_size({"width": 320, "height": 700})
    for view in ("zones", "dimmers/1", "tests/test-lamp", "logs/sd"):
        page.evaluate("p => { location.hash = p; }", view)
        page.wait_for_timeout(200)
        for q in page.locator(".q:visible").all():
            q.focus()
            assert bubble.is_visible()
            box = bubble.bounding_box()
            assert box["x"] >= 0
            assert box["x"] + box["width"] <= 320


def test_every_explanation_is_brief_and_plain(page):
    """What a "?" says: written for someone who's never seen ESPHome, and short."""
    for view in ("dimmers/1", "relays/1", "settings/settings", "settings/self-tests-and-logging", "logs/sd"):
        visit(page, view, f"section[data-view={view.split('/')[0]}]:not([hidden])")
        page.wait_for_timeout(300)
    tips = page.eval_on_selector_all(".q", "qs => qs.map(q => q.dataset.tip).filter(Boolean)")
    assert len(tips) > 60
    for tip in tips:
        assert len(tip) <= 330, tip
        assert not re.search(r"\b(heaters?|aux|modbus|entity_id|PID|boolean|null)\b", tip, re.IGNORECASE), tip


def test_every_icon_is_there_and_none_is_an_emoji(page):
    symbols = set(re.findall(r'<symbol id="([\w-]+)"', (WEB / "icons.svg").read_text()))
    source = "".join(f.read_text(encoding="utf-8") for f in WEB.iterdir() if f.suffix in (".html", ".js"))
    used = set(re.findall(r"icons\.svg#([\w-]+)", source)) | set(re.findall(r"icon\('([\w-]+)'\)", source))
    assert used <= symbols, used - symbols
    emoji = re.compile("[\U0001f000-\U0001faff\u2600-\u27bf\u25a0-\u25ff\ufe0f]")
    assert not emoji.findall(source)


def test_the_safety_warning_once_read_is_never_shown_again_in_any_browser(browser, mock):
    base, device = mock
    device.state["warning_read"] = False
    first = browser.new_context()
    pg = first.new_page()
    pg.goto(f"{base}/")
    pg.wait_for_selector("#dangernote:not([hidden])")
    assert "entirely at your own risk" in pg.inner_text("#dangernote")
    pg.click("#dangerok")
    pg.wait_for_selector("#dangernote", state="hidden")
    assert device.posts[-1] == ("/api/warning", {"read": "1"})
    first.close()

    other = browser.new_context()  # another browser: nothing carried over
    pg = other.new_page()
    pg.goto(f"{base}/")
    pg.wait_for_selector("#tiles .zone-tile")
    assert pg.is_hidden("#dangernote")
    assert "at your own risk" not in pg.inner_text("body")
    go(pg, "settings")
    pg.click("#dangershow")  # still there to read
    assert pg.is_visible("#dangernote")
    pg.click("#dangerok")
    pg.wait_for_selector("#dangernote", state="hidden")
    other.close()


def test_the_safety_warning_stays_if_the_controller_did_not_take_it(browser, mock):
    base, device = mock
    device.state["warning_read"] = False
    pg = browser.new_page()
    pg.route("**/api/warning", lambda route: route.abort())
    pg.goto(f"{base}/")
    pg.click("#dangerok")
    pg.wait_for_selector("#dangermsg:has-text('no answer')")
    assert pg.is_visible("#dangernote")
    pg.close()
    device.state["warning_read"] = True


def test_addresses_from_before_the_dimmers_and_relays_had_their_names_still_work(page):
    visit(page, "heaters/2", "#dimmer-2-body:not([hidden])")
    visit(page, "aux/1", "#relay-1-body:not([hidden])")


def test_job_editor_offers_what_the_controller_has(page):
    go(page, "jobs")
    add_job(page)
    sources = page.eval_on_selector_all("#jsrc option", "o => o.map(x => x.value)")
    labels = page.eval_on_selector_all("#jsrc option", "o => o.map(x => x.textContent)")
    assert "z3t" in sources
    assert "Basking temperature" in labels  # zones by name
    assert "z4t" not in sources
    assert "d4" in sources
    assert "job1" in sources  # other jobs, by id, shown by name
    assert "“Lights” running" in labels
    assert "job4" not in sources  # no such job
    targets = page.eval_on_selector_all("#jdo option", "o => o.map(x => x.value)")
    assert targets == ["relay1", "relay2", "relay3", "relay4", "ha", "sound"]


def test_copy_to_all_zones_checks_the_schedule_first(page, mock):
    _, device = mock
    open_zone(page)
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
    open_test(page, "selftest")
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
    open_test(page, "selftest")
    assert page.input_value("#tmode") == "custom"
    assert page.input_value("#tcron") == "0 12 1 * *"
    device.state["self_test"] = "0 12 * * *"


def test_views_one_at_a_time_with_their_own_address(page):
    assert page.is_visible("section[data-view=overview]")
    assert not page.is_visible("section[data-view=jobs]")
    go(page, "tests")
    assert page.url.endswith("#tests")
    assert page.locator(".views [role=tab][aria-selected=true]").inner_text() == "Tests"
    assert page.get_attribute("#view-tests", "role") == "tabpanel"
    assert not page.is_visible("section[data-view=overview]")
    page.reload()
    page.wait_for_selector("section[data-view=tests]:not([hidden])")  # the address keeps the view
    open_zone(page, 2, "history")
    page.reload()
    page.wait_for_selector("#zone-2-body #zp-history:not([hidden])")  # and the open zone and its part
    page.go_back()
    page.wait_for_selector("section[data-view=tests]:not([hidden])")  # Back returns to the view before


def test_tabs_work_from_the_keyboard(page):
    page.focus("#tab-overview")
    page.keyboard.press("ArrowRight")
    page.wait_for_selector("section[data-view=zones]:not([hidden])")
    assert page.evaluate("document.activeElement.id") == "tab-zones"
    page.keyboard.press("End")
    page.wait_for_selector("section[data-view=logs]:not([hidden])")
    page.keyboard.press("Home")
    page.wait_for_selector("section[data-view=overview]:not([hidden])")


def test_dimmers_list_opens_to_settings_and_the_zones_it_heats(page, mock):
    _, device = mock
    go(page, "dimmers")
    page.wait_for_selector("#dimmer-4 .item-sub:has-text('heats')")
    assert page.locator("#dimmerlist > li").count() == 4
    assert "heats Hot end" in page.inner_text("#dimmer-1 .item-sub")
    page.click("#dimmer-2 .item-toggle")
    page.wait_for_selector("#dimmer-2-body .setting")
    assert page.url.endswith("#dimmers/2")
    labels = page.locator("#dimmer-2-body .setting .label").all_inner_texts()
    assert {"Heats", "PID Kp", "Mode"} <= set(labels)
    assert not any(" linked to zone " in label for label in labels)  # the links are one row, by zone name
    page.locator("#dimmer-2-body .links label", has_text="Basking").click()
    page.wait_for_selector("#dimmer-2-body .links .saved:has-text('Saved')")
    assert device.posts[-1] == ("/api/links", {"heater": "2", "zones": "2,3"})  # zones by id
    assert device.state["heaters"][1]["links"] == [2, 3]
    device.state["heaters"][1]["links"] = [2]
    kp = page.get_by_label("PID Kp").first
    assert kp.get_attribute("step") == "0.1"
    kp.fill("9.5")
    kp.press("Enter")
    page.wait_for_selector("#dimmer-2-body .saved:has-text('Saved')")
    assert device.entities[("number", "Dimmer 2 PID Kp")]["value"] == "9.5"


def test_relays_and_settings_lists(page):
    go(page, "relays")
    page.wait_for_selector("#relay-1 .item-sub:has-text('used by Lights')")
    assert page.locator("#relaylist > li").count() == 4
    page.click("#relay-1 .item-toggle")
    page.wait_for_selector("#relay-1-body .setting")
    assert page.locator("#relay-1-body .setting .label").all_inner_texts() == ["Name", "Mode", "State"]
    go(page, "settings")
    page.wait_for_selector("#settinglist > li")
    names = page.locator("#settinglist .item-name").all_inner_texts()
    assert names == ["General", "Self-tests and logging", "Other"]
    page.click("#set-settings .item-toggle")
    page.wait_for_selector("#set-settings-body .setting")
    assert "SCRAM margin above zone max" in page.inner_text("#set-settings-body")


def test_logs_in_tabs_newest_first_and_filtered(page):
    visit(page, "logs/events", "#lp-events:not([hidden])")
    page.fill("#efilter", "started")
    assert page.locator("#events li").count() == 1
    page.click("#ltab-device")
    page.wait_for_selector("#devlog li.err")
    first = page.locator("#devlog li").first.inner_text()
    assert "SCRAM relay stuck closed" in first  # newest first
    page.select_option("#dlevel", "W")
    assert page.locator("#devlog li").count() == 3
    page.fill("#dfilter", "modbus")
    assert page.locator("#devlog li").count() == 2
    box = page.eval_on_selector("#devlog", "e => getComputedStyle(e).overflowY")
    assert box == "auto"  # a box of its own that scrolls, not the whole page


def test_status_shows_ok_alarms_and_a_scram_with_its_reset(page, mock):
    _, device = mock
    page.wait_for_function("document.querySelector('#status').textContent === 'All OK'")
    assert not page.is_visible("#banner")
    device.entities[("text_sensor", "Alarms")]["value"] = "Clock battery; Dimmer 2 gives no heat"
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
    assert page.is_hidden("#alarms")
    page.click("#status")  # opens the list of what they are
    assert page.locator("#alarmlist li").all_inner_texts() == ["Clock battery", "Dimmer 2 gives no heat"]
    assert page.get_attribute("#status", "aria-expanded") == "true"
    page.click("#status")
    assert page.is_hidden("#alarms")
    device.entities[("text_sensor", "Alarms")]["value"] = "None"


def saved_says(page, card: str, text: str):
    """Waits for a setting in `card` to report `text` beside it."""
    page.wait_for_function(
        "([card, text]) => [...document.querySelectorAll(card + ' .saved')].some(s => s.textContent === text)",
        arg=[card, text],
    )


def test_tests_view_explains_each_check_and_saves_its_settings(page, mock):
    _, device = mock
    go(page, "tests")
    titles = page.locator("#testcards > .item:not([hidden]) > .item-head .item-name").all_inner_texts()
    assert titles == [
        "Relay self-test",
        "Manual relay test",
        "Welded SCRAM relay",
        "Lamp check",
        "Dimmer stuck on",
        "Stuck probe",
        "Lost probe",
        "Clock battery",
        "Independent watcher",
    ]  # no box sensor on this device, so no box card
    open_test(page, "test-lamp")
    page.wait_for_selector("#test-lamp .setting:not([hidden])")
    assert page.url.endswith("#tests/test-lamp")
    watch = page.get_by_label("Watch a lamp at full power for")
    assert watch.input_value() == "20"
    assert watch.get_attribute("max") == "120"
    watch.fill("30")
    watch.press("Enter")
    saved_says(page, "#test-lamp", "Saved")
    assert ("/number/Lamp%20check%3A%20full%20power%20for/set", {"value": "30"}) in device.posts
    assert device.entities[("number", "Lamp check: full power for")]["value"] == "30"
    watch.fill("500")
    watch.press("Enter")
    saved_says(page, "#test-lamp", "5–120")
    page.get_by_label("Check the lamps").uncheck()
    page.wait_for_function("document.querySelector('#test-lamp .chip').textContent === 'Off'")
    assert watch.is_disabled()
    page.get_by_label("Check the lamps").check()
    assert not watch.is_disabled()
    open_test(page, "test-weld")
    page.get_by_label("If it welds").select_option("Stop dimmers and relays, raise an alarm")
    saved_says(page, "#test-weld", "Saved")
    assert device.entities[("select", "Welded SCRAM relay")]["value"] == "Stop dimmers and relays, raise an alarm"
    device.entities[("select", "Welded SCRAM relay")]["value"] = "Keep heating, raise an alarm"
    device.entities[("number", "Lamp check: full power for")]["value"] = "20"


def test_manual_relay_test_holds_the_relay_and_shows_it_live(page, mock):
    _, device = mock
    go(page, "tests")
    open_test(page, "test-relay")
    page.wait_for_function(
        "document.querySelector('#test-relay output') && "
        "document.querySelector('#test-relay output').textContent === 'Closed'"
    )
    assert "100 pulses a second" in page.inner_text("#test-relay")
    page.get_by_label("SCRAM relay").select_option("Hold SCRAM relay open")
    saved_says(page, "#test-relay", "Saved")
    assert device.entities[("select", "Manual relay test")]["value"] == "Hold SCRAM relay open"
    # What the device does next: the readings follow within a couple of seconds.
    device.entities[("binary_sensor", "Output power (SCRAM closed)")]["value"] = False
    device.entities[("sensor", "Dimmer mains (zero-cross)")]["value"] = 0
    page.wait_for_function(
        "[...document.querySelectorAll('#test-relay output')].map(o => o.textContent)"
        ".join('|') === 'Open|0 pulses a second'",
        timeout=5000,
    )
    device.entities[("select", "Manual relay test")]["value"] = "Automatic"
    device.entities[("binary_sensor", "Output power (SCRAM closed)")]["value"] = True
    device.entities[("sensor", "Dimmer mains (zero-cross)")]["value"] = 100


def test_tests_view_shows_what_a_check_has_found(page, mock):
    _, device = mock
    device.entities[("text_sensor", "Alarms")]["value"] = "Dimmer 2 gives no heat; Zone 3 probe not reporting"
    device.entities[("binary_sensor", "Clock battery fault")]["value"] = True
    go(page, "tests")
    page.wait_for_function("document.querySelector('#test-lamp .chip').textContent === 'Found a fault'")
    page.wait_for_function("document.querySelector('#test-clock .chip').textContent === 'Found a fault'")
    page.wait_for_function("document.querySelector('#test-lost .chip').textContent === 'Found a fault'")
    assert page.inner_text("#test-runaway .chip") == "OK"
    device.entities[("text_sensor", "Alarms")]["value"] = "None"
    device.entities[("binary_sensor", "Clock battery fault")]["value"] = False


def open_watcher(page):
    visit(page, "tests/test-watcher", "#test-watcher-body:not([hidden]) #wzones .item")


def test_watcher_card_lists_the_probes_it_watches_by_zone(page, mock):
    """Automatic: the probe of every zone a heater heats, by zone name, with how it is."""
    _, device = mock
    open_watcher(page)
    assert page.locator("#wzones .item-name").all_inner_texts() == ["Hot end", "Cool end", "Basking"]
    assert page.inner_text("#wstate") == "Allowing heating"
    assert page.inner_text("#wsync") == "Up to date"
    page.wait_for_function("document.querySelector('#wallows').textContent === 'Yes'")
    sub = page.inner_text("#wz-1 .item-sub")
    assert sub == "cut-off 54.0 °C (default) · 30.1 °C"  # max 42 + margin 10 + 2
    assert page.is_hidden("#wnone")
    # A zone no heater heats isn't watched; with none, there's nothing to watch.
    device.state["heaters"][1]["links"] = []
    page.evaluate("location.hash = 'tests/test-watcher/1'")
    page.wait_for_function("document.querySelectorAll('#wzones .item').length === 2")
    for heater in device.state["heaters"]:
        heater["links"] = []
    page.evaluate("location.hash = 'tests/test-watcher'")
    page.wait_for_selector("#wnone:not([hidden])")
    assert page.locator("#wzones .item").count() == 0
    restore_zones(device)


def test_watcher_cut_off_is_set_per_zone(page, mock):
    _, device = mock
    open_watcher(page)
    visit(page, "tests/test-watcher/1", "#wz-1-body:not([hidden])")
    cut = page.get_by_label("Watcher cut-off for Hot end")
    assert cut.input_value() == ""  # the default
    assert cut.get_attribute("placeholder") == "54"
    assert cut.get_attribute("max") == "58"
    assert "default 54.0 °C" in page.inner_text("#wz-1-body")
    cut.fill("40")
    cut.press("Enter")
    page.wait_for_selector("#wz-1-body .msg.err")
    assert "above the zone's max (42.0 °C)" in page.inner_text("#wz-1-body .msg.err")
    cut.fill("50")
    cut.press("Enter")
    page.wait_for_selector("#wz-1-body .msg.ok")
    assert device.posts[-1] == ("/api/watcher", {"op": "cut", "zone": "1", "cut": "50"})
    page.wait_for_function("document.querySelector('#wz-1 .item-sub').textContent.includes('cut-off 50.0 °C ·')")
    page.click("#wz-1-body button:text('Use the default')")
    page.wait_for_function("document.querySelector('#wz-1 .item-sub').textContent.includes('(default)')")
    assert device.posts[-1] == ("/api/watcher", {"op": "cut", "zone": "1", "cut": ""})
    assert device.watch_cuts == {}


def test_watcher_says_when_it_is_behind_or_away_and_relays_reset(page, mock):
    _, device = mock
    device.watcher.update(
        sync="unreachable", wire="silent", behind=True, state="Cut: Bus quiet (press Reset watcher)", tripped=True
    )
    device.entities[("binary_sensor", "Watcher allows heating")]["value"] = False
    device.entities[("text_sensor", "Alarms")]["value"] = "Watcher hasn't taken the latest settings"
    open_watcher(page)
    page.wait_for_function("document.querySelector('#wsync').textContent.startsWith('No answer')")
    assert page.inner_text("#wsync").endswith("(for over 10 minutes)")
    assert page.inner_text("#wlink").startswith("Down, and no answer over Wi-Fi. The wire: nothing arrives on pin 18")
    page.wait_for_function("document.querySelector('#test-watcher .chip').textContent === 'Found a fault'")
    page.wait_for_function("document.querySelector('#wallows').textContent === 'No'")
    page.click("#wreset")
    page.wait_for_selector("#wmsg.ok")
    assert device.posts[-1] == ("/api/watcher", {"op": "reset"})
    device.watcher.update(sync="in_step", wire="deaf", wifi=True)
    page.wait_for_function("document.querySelector('#wlink').textContent.startsWith('Wi-Fi, because the wire is down')")
    assert "nothing reaches the watcher from pin 42" in page.inner_text("#wlink")
    device.watcher.update(wire="garbled")
    page.wait_for_function("document.querySelector('#wlink').textContent.includes('nothing valid')")
    page.wait_for_function("document.querySelector('#wstate').textContent === 'Allowing heating'")
    device.watcher.update(sync="in_step", wire="ok", wifi=False, behind=False)
    page.wait_for_function("document.querySelector('#wlink').textContent === 'Wire'")
    device.entities[("binary_sensor", "Watcher allows heating")]["value"] = True
    device.entities[("text_sensor", "Alarms")]["value"] = "None"


# Checks every element against its card; kept in its own file (no JavaScript inside Python).
OVERFLOW_CHECK = (Path(__file__).parent / "overflow-check.js").read_text()


# Every view, and the parts of each that open.
OVERFLOW_VIEWS = [
    "overview",
    "zones",
    "zones/1/schedule",
    "probes",
    "probes/7",
    "zones/1/history",
    "zones/1/settings",
    "dimmers/1",
    "relays/1",
    "jobs",
    "tests/selftest",
    "tests/test-lamp",
    "tests/test-watcher/1",
    "settings/settings",
    "logs/events",
    "logs/device",
    "logs/sd",
    "logs/relays",
]


@pytest.mark.parametrize("width", [1440, 1000, 820, 600, 390, 320])
def test_nothing_spills_out_of_its_box(browser, mock, width):
    base, device = mock
    device.state["ha"]["behind"] = True  # with the notice that Home Assistant is behind
    pg = browser.new_page(viewport={"width": width, "height": 900})
    pg.goto(f"{base}/")
    pg.wait_for_selector("#tiles .zone-tile")
    problems = {}
    for view in OVERFLOW_VIEWS:
        visit(pg, view, "main > section:not([hidden])")
        if view == "zones":
            pg.click("#zadd")  # the new zone form
        if view == "jobs":
            open_job(pg, 2)
        if view == "tests/selftest":
            pg.select_option("#tmode", "weekly")
        if view == "probes":
            finish_scan(device)  # a list to lay out
        if view == "logs/sd":
            pg.wait_for_selector("#filedays a")
        pg.wait_for_timeout(400)
        found = pg.evaluate(OVERFLOW_CHECK)
        if found:
            problems[view] = found
    pg.close()
    device.state["ha"]["behind"] = False
    assert problems == {}


def test_probes_are_found_and_shown_with_their_zone(page, mock):
    _, device = mock
    go(page, "probes")
    page.click("#pfind")
    page.wait_for_selector("#pprogress:not([hidden])")
    assert ("/api/probes", {"op": "scan"}) in device.posts
    finish_scan(device)
    page.wait_for_function("document.querySelectorAll('#probelist .item').length === 4", timeout=5000)
    assert page.locator("#probelist .item-name").all_inner_texts() == ["Probe 2", "Probe 3", "Probe 4", "Probe 7"]
    subs = page.locator("#probelist .item-sub").all_inner_texts()
    assert subs[0] == "30.1 °C · 60.0 % RH · used by Hot end"
    assert subs[3] == "24.5 °C · 71.0 % RH · not in a zone"
    assert page.is_hidden("#pprogress")
    assert page.inner_text("#pcount") == "4 probes answering"
    device.probes["found"][3]["answering"] = False  # unplugged: no scan needed for the page to say so
    page.wait_for_function("document.querySelector('#pcount').textContent === '3 probes answering'", timeout=5000)
    assert page.locator("#probelist .item-sub").all_inner_texts()[3] == "not answering (unplugged?) · not in a zone"


def test_addresses_kept_for_unplugged_probes_can_be_freed(page, mock):
    _, device = mock
    device.probes["kept"] = [{"address": 9, "had": True}, {"address": 32, "had": False}]
    finish_scan(device)
    go(page, "probes")
    page.wait_for_selector("#pkept:not([hidden])")
    assert page.locator("#pkeptlist .kept-text").all_inner_texts() == [
        "9: a probe that isn't answering now",
        "32: given to a probe, never answered there",
    ]
    page.click("#kept-32 button")
    page.wait_for_selector("#kept-32", state="detached", timeout=5000)
    assert ("/api/probes", {"op": "free", "from": "32"}) in device.posts
    assert page.inner_text("#pkeptmsg") == "Address 32 is free for another probe."
    page.click("#kept-9 button")
    page.wait_for_selector("#pkept", state="hidden", timeout=5000)  # none left


def test_a_new_probe_is_given_an_address(page, mock):
    _, device = mock
    device.bus[1] = (22.0, 55.0)
    finish_scan(device)
    go(page, "probes")
    page.wait_for_selector("#probe-1")
    assert page.inner_text("#probe-1 .item-name") == "New probe"
    assert page.inner_text("#probe-1 .item-sub").startswith("Found: giving it an address of its own")
    device.probes["readdress"] = {"state": "power_cycle", "from": 1, "to": 5}
    page.wait_for_function(
        "document.querySelector('#probe-1 .item-sub').textContent.startsWith("
        "'Set to address 5, which it uses from its next power-up.')",
        timeout=5000,
    )
    assert page.is_hidden("#pre")  # said once, on the probe's own line
    page.click("#probe-1 .item-toggle")
    page.wait_for_selector("#probe-1-body:not([hidden])")
    assert page.locator("#probe-1-body button:visible").all_inner_texts() == []  # nothing to do by hand
    device.probes["readdress"] = {"state": "unconfirmed", "from": 1, "to": 5}
    page.wait_for_function(
        "document.querySelector('#probe-1 .item-sub').textContent.includes(\"didn't confirm it\")", timeout=5000
    )
    device.bus.pop(1)
    device.probes["readdress"] = {"state": "power_cycle", "from": 1, "to": 5}
    finish_scan(device)
    page.wait_for_function("document.querySelector('#pre').textContent.includes('set to address 5')", timeout=5000)
    device.probes["readdress"] = {"state": "idle", "from": 0, "to": 0}
    finish_scan(device)


def test_a_zones_probe_takes_its_zone_to_a_new_address(page, mock):
    _, device = mock
    finish_scan(device)
    go(page, "probes")
    page.wait_for_selector("#probe-2")
    page.click("#probe-2 .item-toggle")
    page.wait_for_selector("#probe-2-body:not([hidden])")
    assert page.locator("#probe-2-body button:visible").all_inner_texts() == [
        "Save",
        "Save",
        "Change",
    ]  # in a zone already
    page.fill("#probe-2-to", "1")
    page.click("#probe-2-body button:has-text('Change')")
    page.wait_for_function(
        "document.querySelector('#probe-2 .msg').textContent.includes('1 is where new probes arrive')"
    )
    page.fill("#probe-2-to", "5")
    page.click("#probe-2-body button:has-text('Change')")
    page.wait_for_selector("#probe-5", timeout=15000)
    assert ("/api/probes", {"op": "move", "from": "2", "to": "5"}) in device.posts
    assert page.locator("#probe-5 .item-sub").inner_text().endswith("used by Hot end")
    device.bus[2] = device.bus.pop(5)
    device.state["zones"][0]["address"] = 2
    finish_scan(device)


def test_a_probe_gets_a_new_address_and_is_added_as_a_zone(page, mock):
    _, device = mock
    finish_scan(device)
    go(page, "probes")
    page.wait_for_selector("#probe-7")
    page.click("#probe-7 .item-toggle")
    page.wait_for_selector("#probe-7-body:not([hidden])")
    page.fill("#probe-7-to", "3")
    page.click("#probe-7-body button:has-text('Change')")
    page.wait_for_function("document.querySelector('#probe-7 .msg').textContent.includes('already on the bus')")
    page.fill("#probe-7-to", "9")
    page.click("#probe-7-body button:has-text('Change')")
    page.wait_for_selector("#probe-9", timeout=15000)
    assert ("/api/probes", {"op": "readdress", "from": "7", "to": "9"}) in device.posts
    page.wait_for_function("document.querySelector('#pre').textContent.includes('now answers at 9')")
    page.click("#probe-9 .item-toggle")
    page.click("#probe-9-body button:has-text('New zone with this probe')")
    page.wait_for_selector("#znew:not([hidden])")
    assert page.is_checked("#znprobes [data-probe='9']")
    device.bus[7] = device.bus.pop(9)


def corrections(device) -> list[dict]:
    return [q for path, q in device.posts if path == "/api/probes" and q["op"] == "calibrate"]


def test_one_probe_is_corrected_by_hand(page, mock):
    _, device = mock
    device.offsets.clear()
    finish_scan(device)
    go(page, "probes")
    page.click("#probe-7 .item-toggle")
    page.wait_for_selector("#probe-7-body:not([hidden])")
    assert page.input_value("#probe-7-temp") == "0"
    page.fill("#probe-7-temp", "25")
    page.click("#probe-7-cal button")
    page.wait_for_function("document.querySelector('#probe-7-cal .saved').textContent.includes('between −20 and 20')")
    assert not [q for q in corrections(device) if q["from"] == "7"]
    page.fill("#probe-7-temp", "-6.5")
    page.fill("#probe-7-rh", "4")
    page.click("#probe-7-cal button")
    page.wait_for_function(
        "document.querySelector('#probe-7 .item-sub').textContent.startsWith('18.0 °C · 75.0 % RH · corrected')",
        timeout=5000,
    )
    assert corrections(device)[-1] == {"op": "calibrate", "from": "7", "temp": "-6.5", "rh": "4"}
    said = page.inner_text("#probe-7-cal .raw")
    assert "itself reads 24.5 °C and 71.0 % RH" in said
    assert "51.5 °C corrected" in said  # where the power is always cut
    device.offsets.clear()


def test_probes_are_matched_to_each_other_or_to_a_meter(page, mock):
    _, device = mock
    device.offsets.clear()
    device.offsets[3] = (0.0, 5.0)
    was = dict(device.bus)
    device.bus.update({2: (21.0, 50.0), 3: (24.0, 60.0), 4: (22.5, 55.0)})
    finish_scan(device)
    go(page, "probes")
    page.wait_for_selector("#pcal:not([hidden])")
    page.click("#calgo")
    assert page.inner_text("#calmsg") == "Tick the probes to match"
    page.check("#calprobes [data-cal='2']", force=True)
    page.click("#calgo")
    assert "two or more" in page.inner_text("#calmsg")
    page.check("#calprobes [data-cal='3']", force=True)
    page.check("#calprobes [data-cal='4']", force=True)
    page.click("#calgo")
    page.wait_for_selector("#calmsg.ok")
    assert device.offsets == {2: (1.5, 0.0), 3: (-1.5, 5.0), 4: (0.0, 0.0)}  # humidity left alone
    page.wait_for_function(
        "[...document.querySelectorAll('#calprobes b')].slice(0, 3).every((b) => b.textContent.startsWith('22.5'))",
        timeout=5000,
    )
    page.select_option("#cal-temp", "typed")
    page.fill("#cal-temp-value", "23.1")
    page.select_option("#cal-rh", "average")
    page.click("#calgo")
    page.wait_for_function("document.querySelector('#calprobes b').textContent.startsWith('23.1')", timeout=5000)
    assert {a: t for a, (t, _) in device.offsets.items()} == {2: 2.1, 3: -0.9, 4: 0.6}
    page.fill("#cal-temp-value", "60")
    before = dict(device.offsets)
    page.click("#calgo")
    page.wait_for_function("document.querySelector('#calmsg').textContent.includes('Nothing was changed')")
    assert device.offsets == before
    device.offsets.clear()
    device.bus = was
    finish_scan(device)


def test_dimmers_relays_and_probes_are_given_names(page, mock):
    _, device = mock
    go(page, "dimmers")
    page.click("#dimmer-1 .item-toggle")
    page.wait_for_selector("#dimmer-1-name")
    assert page.input_value("#dimmer-1-name") == "Lamp 1"
    page.fill("#dimmer-1-name", "Basking lamp")
    page.click("#dimmer-1-body .setting.name button")
    page.wait_for_selector("#dimmer-1-body .setting.name .saved:has-text('Saved')")
    assert device.posts[-1] == ("/api/names", {"kind": "dimmer", "n": "1", "name": "Basking lamp"})
    page.wait_for_selector("#dimmer-1 .item-name:text('Basking lamp')")
    page.wait_for_selector("#dhanote:not([hidden])", timeout=15000)  # Home Assistant: at the next build

    go(page, "relays")
    page.click("#relay-2 .item-toggle")
    page.wait_for_selector("#relay-2-name")
    assert page.input_value("#relay-2-name") == ""  # unnamed: its own name is the placeholder
    assert page.get_attribute("#relay-2-name", "placeholder") == "Relay 2"
    page.fill("#relay-2-name", "Fogger")
    page.press("#relay-2-name", "Enter")
    page.wait_for_selector("#relay-2 .item-name:text('Fogger')")
    relay = [r["name"] for r in device.state["relays"]].index("Relay 2") + 1
    assert device.posts[-1] == ("/api/names", {"kind": "relay", "n": str(relay), "name": "Fogger"})

    finish_scan(device)
    go(page, "probes")
    page.click("#probe-7 .item-toggle")
    page.wait_for_selector("#probe-7-name")
    page.fill("#probe-7-name", "Spare hide probe")
    page.click("#probe-7-body .setting.name button")
    page.wait_for_selector("#probe-7 .item-name:text('Spare hide probe')", timeout=15000)
    assert page.inner_text("#probe-7 .item-sub").startswith("address 7 · ")
    page.click("#probe-7-body button:has-text('New zone with this probe')")
    page.wait_for_selector("#znew:not([hidden])")
    assert page.input_value("#znname") == "Spare hide probe"  # the zone starts with the probe's name
    assert page.is_checked("#znprobes [data-probe='7']")
    page.click("#zncancel")

    device.state["heaters"][0]["label"] = "Lamp 1"
    device.state["relays"][relay - 1]["label"] = "Relay 2"
    device.probe_names.clear()
    device.state["ha"]["behind"] = False


def test_schedule_editor_follows_its_zone(page, mock):
    """The editor shows the open zone's own schedule, also when that's changed elsewhere, and never
    what it held for a zone that has gone."""
    _, device = mock
    before = [dict(z) for z in device.state["zones"]]
    first, second = device.state["zones"][:2]
    go(page, "zones")
    page.click(f"#zone-{first['id']} .item-toggle")
    page.wait_for_selector("#rows input[type=number]")

    first["schedule"], first["points"] = "00:00=26", [{"m": 0, "t": 26, "s": "linear", "r": 0}]
    page.wait_for_function("document.querySelector('#rows input[type=number]').value === '26'", timeout=15000)

    second["schedule"], second["points"] = "00:00=22", [{"m": 0, "t": 22, "s": "linear", "r": 0}]
    device.state["zones"].remove(first)
    page.wait_for_selector(f"#zone-{first['id']}", state="detached", timeout=15000)
    page.click(f"#zone-{second['id']} .item-toggle")
    page.wait_for_selector("#rows input[type=number]")
    assert page.input_value("#rows input[type=number]") == "22"
    page.click("#save")
    page.wait_for_function("document.querySelector('#msg').textContent === 'Saved'")
    _path, sent = next(p for p in reversed(device.posts) if p[0] == "/api/schedule")
    assert sent["zone"] == str(second["id"])
    assert sent["s"].startswith("00:00=22")
    device.state["zones"][:] = before


def test_job_limits_with_units_survive_the_editor(page, mock):
    _, device = mock
    job = device.jobs[0]
    before = job["def"]
    job["def"] = "name=Mist;run=always;max=2h;rest=30s;do=relay1"
    go(page, "jobs")
    page.wait_for_selector(f"#job-{job['id']} .item-sub:has-text('all the time')", timeout=15000)
    open_job(page, job["id"])
    assert page.input_value("#jmax") == "120"
    assert page.input_value("#jrest") == "0.5"
    assert ";max=120;rest=0.5;" in page.input_value("#jraw")
    job["def"] = before


def test_controller_not_answering(browser, mock):
    """Nothing says OK or Saved when the controller can't be reached."""
    base, _ = mock
    page = browser.new_page()
    page.goto(f"{base}/#tests/test-runaway")
    page.wait_for_function("document.querySelector('#test-runaway .chip').textContent === 'OK'")
    go(page, "dimmers")
    page.click("#dimmer-1 .item-toggle")
    tick = page.locator("#dimmer-1-body .links input").first
    was = tick.is_checked()
    page.route("**/*", lambda route: route.abort())
    tick.click()
    page.wait_for_function("document.querySelector('#dimmer-1-body .links .saved').textContent.includes('no answer')")
    assert tick.is_checked() == was
    go(page, "tests")
    page.wait_for_function("document.querySelector('#test-runaway .chip').textContent === '–'")
    page.wait_for_function("document.querySelector('#status').textContent === 'Offline'", timeout=15000)
    page.close()


def test_lost_watcher_shows_on_its_card(page, mock):
    _, device = mock
    device.entities[("text_sensor", "Alarms")]["value"] = "No contact with the watcher, by wire or Wi-Fi"
    go(page, "tests")
    page.wait_for_function("document.querySelector('#test-watcher .chip').textContent === 'Found a fault'")
    device.entities[("text_sensor", "Alarms")]["value"] = "None"
