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

Read the warning on the page first. Then follow the steps, in order, under **Commissioning** at the end of
[design-and-wiring.html](design-and-wiring.html#commissioning) (download it and open it in a browser):
they cover the relays, probes, zones, lamps, the watcher and Home Assistant. Don't connect lamps
before the relay checks there pass.
