# Getting started

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

The controller can be built two ways. Both use the same packages; they differ only in where the
device's name, Wi-Fi, API key and OTA come from.

| Device | Package to import | Command-line config |
|---|---|---|
| Controller (LOLIN S3 PRO) | `packages/viv-controller.yaml` | `packages/standalone/viv-controller.yaml` |
| Independent watcher (ESP32-C3, optional) | `packages/viv-watcher.yaml` | `packages/standalone/viv-watcher.yaml` |
| Probe re-addressing (one-off) | `packages/probe-readdress.yaml` | `packages/standalone/probe-readdress.yaml` |

## With an ESPHome instance (the ESPHome Device Builder in Home Assistant)

The instance already gives every device its name, Wi-Fi, API encryption key and OTA password from
its own secrets. Keep those and import the rest.

1. In the Device Builder, **New device** → name it (e.g. `viv-controller`) → ESP32-S3. Skip
   installing for now.
2. **Edit** it. Keep `esphome:` (name), `api:` (encryption key), `ota:`, `wifi:` and
   `captive_portal:` as the instance wrote them. **Delete its `esp32:` block**: the package sets
   the board, and an `esp32:` block in your file would override it. Then add:

   ```yaml
   external_components:
     - source: github://GarbledMess/esphome-viv-controller@main
       refresh: always

   packages:
     viv:
       url: https://github.com/GarbledMess/esphome-viv-controller
       ref: main
       files: [packages/viv-controller.yaml]
       refresh: always
   ```

   `refresh: always` makes every install fetch the latest `main`. Without it ESPHome reuses its
   copy of the repository for a day (`refresh` defaults to `1d`), so an install soon after an
   update can still build the old code, and the old page.

3. Add the web page login to the instance's secrets (**Secrets** at the top right of the Device
   Builder):

   ```yaml
   web_username: "admin"
   web_password: "a long password you don't use elsewhere"
   ```

4. **Install**. The first install has to be over USB; after that, over the air.

To change a pin, add it under `substitutions:` in your device's file (the names are at the top
of `packages/hardware/lolin-s3-pro.yaml`). Zones (probes) and jobs are set up on the controller's
page, not in YAML. Do the same for the watcher with
`packages/viv-watcher.yaml` and an ESP32-C3 device.

**Private repository:** an ESPHome instance can only fetch `github://` sources it can read.
While the repository is private, use a git URL with a read-only access token instead:

```yaml
external_components:
  - source:
      type: git
      url: https://<token>@github.com/GarbledMess/esphome-viv-controller
      ref: main
    refresh: always
packages:
  viv:
    url: https://<token>@github.com/GarbledMess/esphome-viv-controller
    ref: main
    files: [packages/viv-controller.yaml]
    refresh: always
```

## With the ESPHome command line (no instance)

`packages/standalone/` holds the parts an instance would provide: the network (`network.yaml`:
Wi-Fi, fallback hotspot, encrypted API and OTA), the secrets template, and a ready-to-build config
for each device.

```sh
cd packages/standalone
cp secrets.example.yaml secrets.yaml      # fill it in; git ignores it
esphome run viv-controller.yaml           # first time over USB
```

## Commissioning

1. **Re-address the probes.** Flash the probe re-addressing tool (table at the top), connect probe 2 alone and set its address to 2, then do the same for probe 3. Power-cycle each probe after the change.
2. **Flash the main firmware.** Read the warning on its page. Every dimmer starts **Off**.
3. **Set the clock.** It sets itself over SNTP and is stored in the DS3231. "Clock not set" should clear.
4. **Test SCRAM before connecting lamps:**
   - Set dimmer 1 to Manual at 0 %.
   - After about 15 s, "Output power (SCRAM closed)" turns on and "Dimmer mains (zero-cross)" reads about 100 Hz.
   - Press **SCRAM test**: the relay drops and the reading falls to 0.
   - Press **SCRAM reset**: it closes again.
5. **Bench-test each dimmer channel** with a lamp at 10–15 % in a warm enclosure.
   Then press **Run self-test**: the log should say "Relay self-test: SCRAM relay passed" (and, with a watcher, "watcher back, passed").
6. **Set up the zones** on the page: a new controller has none. **Probes** → **Find probes** lists
   every probe on the bus; open one and **Add as zone** (or **Zones** → **Add zone**). Then the
   dimmers' **Heats**, each
   zone's min/max and schedule, and the SCRAM margin. Then switch dimmers to **Auto**. Build and
   install once more so Home Assistant gets an entity set per zone and job (see
   [interface.md](interface.md#home-assistant)).
7. **Watcher (if fitted).** Flash the watcher to the C3 (table at the top), wire it as in [watcher.md](watcher.md) (including the serial pair to LOLIN pins 42 and 18), and give it the same `web_username` and `web_password` secrets as the controller for its own page. Turn on **Fitted** on the controller's page (Tests, Independent watcher): the controller sends it the probes to watch (those of zones a dimmer heats) and their cut-offs, and the card should say "Up to date". Its state should read "Allowing heating" once the probes have answered. Then press **Run self-test**: the log should end with "watcher back, passed". Test it once for real: set a zone's watcher cut-off (on that card) just above its max but below its current temperature, or briefly lower the zone's max; the watcher should cut, the main controller should trip SCRAM, and both resets bring it back.

## Updating from fixed zones and jobs

Firmware before zones and jobs moved onto the page had three zones and eight job slots in YAML,
each with its own entities. On its first start the new firmware builds its lists from what that
firmware stored, once:

- **Zones:** none. The old firmware's three zones came from YAML, not from you: add the zones you
  want on the page (Probes lists every probe on the bus; Add as zone).
- **Jobs:** every "Job N" slot that held text becomes a job with id N, on or off as "Job N enabled"
  was; empty slots are dropped. "job3" in another job still means the same job.
- Dimmer tuning records, settings and SCRAM's latch are unchanged; no dimmer retunes because of the
  update.

The event log says "No zones yet: add them on the page" and "Jobs carried over from the previous
firmware: N". The old zone and job entities disappear from Home Assistant; build and
install once more (the first build can't read the lists from the old firmware) to get the new
per-zone and per-job entities. A carried-over job that reads a zone ("z1t") shows an error until
you add a zone and change the job to use it.
