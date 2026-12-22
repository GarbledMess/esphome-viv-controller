# Logging to the microSD card

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

The LOLIN S3 PRO's built-in slot is used:
- **Detection:** there's no card-detect wire, so the controller tries to mount a card every 15 s. Once mounted, it checks the card every 30 s. Insert a card at any time and logging starts within about 15 s. Remove it, or let it fail, and the controller unmounts it and carries on.
- **Non-blocking:** all card access runs on a separate low-priority task. The control loop only drops a record into a queue and never waits, so a slow, missing or faulty card can't affect heating.
- **Card format:** the card must already be **FAT32** formatted. The controller never formats a card itself. Any size up to 32 GB works directly.
- **Home Assistant:** "SD card present" and "SD card free space" are available as entities.

## Log format: built for fast reading, writing and searching

Data is stored as compact binary (RLOG v2), one file per day. The layout makes every common operation cheap:

| Operation | How | Cost |
|---|---|---|
| Write a minute | Each day file is created once at full size, with a fixed slot per minute. Records are batched and written every 5 minutes into their slots. | One small in-place write every 5 min. The file never grows, so the FAT table and directory entry aren't rewritten as it fills. |
| Read any time | The record for minute *m* is always at `header size + m × record size` (the header is 1024 bytes with the default setup). | One seek. Records never straddle a 512-byte sector, so one record is one sector read. |
| Long-range graph | The page reads only the minutes it plots, e.g. every 15th minute for 30 days. | About 2,000 records, regardless of range. |
| Search days | Each file's first sector holds a running day summary: min and max of every value, and each relay's on-minutes. | One sector per day with the default setup (more only with dozens of zones): a year's search reads about 365 sectors, not 17 MB. |

- **Columns:** each zone's temperature (the one its heating follows), humidity and target, then the dimmers, then the temperature and humidity of each probe in a zone with several, then the relays. They're set when the controller starts: a zone or probe added on the page is logged from the next restart (the event log says so). A probe's columns go by its address ("Probe 5 temperature"), so giving it a new name doesn't split its history.
- **Size:** 32 bytes a minute with 3 zones and 4 dimmers, so 47 kB a day, about **17 MB a year**. Any card holds decades.
- **Values:** every zone's temperature, humidity and target, every dimmer's output %, and every relay's state, at 0.1 resolution. There's no fixed limit on zones, dimmers or relays. Only a layout of several hundred zones is too big for the format; the controller then logs an error and doesn't write to the card.
- **Days are UTC days.** In the UK that's the same as the calendar day in winter. In summer each file runs from 01:00 to 01:00. This avoids losing or duplicating an hour when the clocks change. The page and the CSV export show local time.
- **Power cuts** lose at most the last 5 minutes, the unwritten batch. Everything already on the card stays valid, because files never change size.
- **Older files:** files written by earlier firmware (RLOG v1) still read, on the page and with `rlog2csv.py`. A v1 day file is never written to again: the first record after updating starts a fresh file for that day, and the v1 part is kept as `YYYYMMDD-1.rlg`.
- **Config changes:** each file's header names its columns. If you change the number of zones, dimmers or relays mid-day, the earlier part of that day is kept as `YYYYMMDD-1.rlg`.

Files, in `/logs` on the card:
- `YYYYMMDD.rlg`: one day of minute data.
- `undated.rlg`: records made before the clock was set, stamped with time since boot. These are appended in order; if the zones change in between, the earlier file is kept as `undated-1.rlg`.
- `events-YYYYMM.txt` (`events.txt` while the clock isn't set): plain text, one line per event. Events are SCRAM trips and resets, alarms raised and cleared, relay switching, schedule changes, and controller starts. They're written immediately.

## Viewing and downloading

Each zone's **History** tab on the controller's page has a **Long-term history** card:
- the last 7 or 30 days in detail, or the last 90 days or year as daily min/max;
- **Search the last year:** for example, "Hot end temperature above 40". It lists the matching days. Click one to see that day minute by minute, with the exact times above the threshold.

The file list offers each `.rlg` file as **CSV**, converted on the controller as it downloads, or **raw**. JSON is available too:
`/api/logdata?from=YYYYMMDD&days=N&step=M` and `/api/logsummary?from=YYYYMMDD&days=N`.

On a PC, `tools/rlog2csv.py` (Python 3, no extra packages) decodes raw files:

```
python rlog2csv.py 20261118.rlg                      # CSV to the screen
python rlog2csv.py logs/*.rlg -o all.csv             # every day into one CSV
python rlog2csv.py logs/*.rlg --summary              # per-day min/max, reading headers only
python rlog2csv.py logs/*.rlg --find "Hot end temperature>40"
```

Relay switch-on counts and accumulated on-time are kept in the controller's flash, saved every 30 minutes, so they survive reboots whether or not a card is fitted.
