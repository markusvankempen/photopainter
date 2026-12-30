# Photo & Quote Painter

### A little gallery. A literary clock. One colorful e-paper frame.

Photo & Quote Painter turns the [Waveshare PhotoPainter](https://www.waveshare.com/photopainter.htm)
into a rotating display for personal photos and time-themed passages. A colorful
startup welcome introduces the frame; afterward, it alternates between literature
and pictures throughout the day.

![The PhotoPainter showing a photograph with the date and time in the top-right corner](images/photo-mode.jpg)

*Photo mode: a personal image with a configurable date and time overlay.*

![The frame displaying a time-themed literary passage](images/quote-mode.jpg)

*Literature mode: a passage from [Lady Audley's Secret by Mary Elizabeth
Braddon](https://www.gutenberg.org/ebooks/8954), published in 1862. Project
Gutenberg identifies this edition as public domain in the United States.*

---

## At a glance

| | |
|---|---|
| **Frame** | Original [Waveshare PhotoPainter](https://www.waveshare.com/photopainter.htm) ([product wiki](https://www.waveshare.com/wiki/PhotoPainter)) |
| **Display** | 7.3-inch, seven-color e-paper; 800 × 480 pixels |
| **Controller** | RP2040 |
| **Storage** | FAT32 microSD card for pictures, passages, and settings |
| **Clock** | PCF85063 real-time clock; UTC internally, local time on screen |
| **Connection** | USB-C for power, firmware installation, and serial commands |
| **Default page interval** | 15 minutes, aligned to the clock |

E-paper holds its image without continuously refreshing. A full color refresh
takes roughly 35 seconds; the controller remains awake between page turns, so
the system still consumes power between refreshes.

Waveshare lists the PhotoPainter (B) as an alternative; this project targets the
original PhotoPainter and has not been verified on the (B) model.

## Two ways to enjoy the frame

### Literature clock

At each scheduled update, the frame looks for a passage mentioning the current
local time. It highlights the time phrase and displays the book title and author.
When several passages match the same minute, the starting passage changes by
date; the NEXT button cycles through the available choices.

### Photo gallery

The frame can show personal photos during scheduled windows or when no passage is
available for the current minute. An optional date and time overlay can appear in
any corner. By default, a photo window starts two minutes past each hour and
lasts five minutes. Photo-window boundaries can cause extra refreshes between
the normal 15-minute page turns.

> **Repository scope:** This is a documentation-only repository. It does not
> contain the firmware source, a firmware download, the quote collection, or
> the personal photo collection. The build, card preparation, and helper-script
> instructions below require a separate copy of the project source and assets.

## Getting started with a configured frame

1. Insert the prepared FAT32 microSD card and power the frame over USB-C.
2. The startup welcome appears briefly, followed by the regular clock or photo
   page. Each full-screen refresh takes approximately 35 seconds.
3. If the clock is unset, connect a serial terminal at **115200 baud** and
   enter `time YYYY-MM-DD HH:MM` using the current local date and time. Or,
   with the separate source checkout, use the time-sync script below.

4. Type `help` to explore the settings. Changes such as the interval, time zone,
   welcome message, and photo settings are saved to the microSD card.

The default time zone is **Eastern Time**, with automatic EST/EDT changes. The
RTC stores UTC; a backup battery preserves the clock when power is removed but
does not set it. After upgrading from firmware 0.13.0 or earlier, set the clock
once because older firmware stored local time.

For Eastern times that are skipped or repeated during a daylight-saving change,
use `syncutc YYYY-MM-DD HH:MM:SS` instead of entering an ambiguous local time.

## Make it yours

Connect over USB serial and try:

| Command | What it does |
|---|---|
| `interval 15` | Change pages at 15-minute clock marks. |
| `interval random` | Choose a fresh 1–15 minute interval for each page. |
| `timezone eastern` | Use Eastern Time with daylight saving. |
| `timezone utc+05:30` | Use a fixed UTC offset. |
| `orient landscape` | Use the landscape layout. |
| `welcome Hello there :smile:` | Set the startup message; up to 60 ASCII characters. |
| `welcome off` | Disable the startup welcome. |
| `welcome default` | Restore the default welcome. |
| `color greet blue` | Set the welcome and greeting text color. |
| `photooverlay both` | Show date and time on automatic photos. |
| `photoposition top-right` | Put the photo overlay in the upper-right corner. |
| `photos no` | Disable automatic photos. |
| `next` | Show the next passage for the current minute. |
| `status` | Inspect the clock and current settings. |

The display uses hand-drawn icons: use codes such as `:smile:`, `:joy:`, and
`:heart:` in welcome messages rather than pasting phone emoji. The welcome
appears for about 10 seconds after its refresh, followed by another refresh for
the normal page. Disabling it avoids that extra startup refresh.

## Pictures and passages on the card

Pictures go in `pic/` as 24-bit BMP files. Landscape images sized **800 × 480**
match the panel; portrait images can be supplied separately. Passage files live
in `quotes/`, one file per hour, using `HH.txt` names. Settings are stored as
small text files on the card.

| Path | Purpose |
|---|---|
| `pic/` | Personal BMP images |
| `quotes/00.txt` … `quotes/23.txt` | Time-indexed passages |
| `clock.txt` | Page interval, including `random` |
| `orient.txt` | `landscape` or `upright` |
| `welcome.txt` | Optional startup message or `off` |
| `timezone.txt` | Saved time zone |
| `utc.txt` | Managed UTC clock-initialization marker |

## How the system works

The firmware runs on the RP2040 inside the original frame. Core 0 reads the
microSD card through FatFs, communicates with the RTC, draws pages in memory,
drives the panel, and manages the scheduler and watchdog. Core 1 reads the USB
serial console. Commands that need core 0 can be queued during a refresh;
informational commands remain responsive.

The RTC and software clock use UTC. The selected time zone is applied when
choosing a passage, scheduling pages, and drawing dates and times. Eastern Time
uses the current US daylight-saving rules; fixed UTC offsets do not change
automatically. Fixed page intervals align to clock marks, while photo-window
edges may trigger additional refreshes. The time visible on the panel is from
the start of the last draw, not a continuously updated clock.

The panel has seven colors and uses full-screen refreshes, not a partial
update. Landscape is the default orientation, rotated for this frame's mounting;
upright uses a portrait canvas. Serif text is drawn from bitmap fonts with
dithered edges. Welcome icons are drawn by the firmware rather than rendered
from Unicode emoji.

## Building the firmware

These instructions describe the project source checkout, **not this
documentation repository**. You must obtain the project source and its local
libraries separately before the commands will work.

### Prerequisites

- CMake and Make.
- The Raspberry Pi [Pico SDK](https://github.com/raspberrypi/pico-sdk), including
  its submodules.
- An Arm GNU toolchain containing `arm-none-eabi-gcc` and newlib. The project
  has been built with Arm GNU Toolchain 14.2.Rel1. A separate build was
  configured with Pico SDK 2.3.1 and Arm GNU Toolchain 13.3.Rel1. Some
  toolchain distributions omit newlib.
- Python 3 for the optional helper scripts; Pillow for photo conversion and
  pyserial for automatic time synchronization.

Install the SDK and toolchain using their respective instructions. From the
root of the separate project checkout, set the paths for your own machine:

```sh
export PICO_SDK_PATH="/path/to/pico-sdk"
export PATH="/path/to/arm-gnu-toolchain/bin:$PATH"
cd Pico_ePaper_73
cmake -S . -B build
cmake --build build -j8
```

The resulting firmware is `build/epd.uf2`. The CMake project builds the main
application and time-zone code, links the local display, storage and RTC
libraries, and enables USB serial and multicore support. If changing SDKs or
compilers, configure a fresh build directory so an old CMake cache does not
silently select a different toolchain.

### Flashing

1. Connect the frame to the computer with a USB data cable.
2. Hold **BOOT**, press **RUN**, then release **BOOT**. The `RPI-RP2` drive
   should appear.
3. Copy the newly built `epd.uf2` to that drive. The frame reboots after the
   copy; allow time for the e-paper refresh.

For example, on macOS, from the project root:

```sh
cp -X Pico_ePaper_73/build/epd.uf2 /Volumes/RPI-RP2/
```

Flashing replaces the frame's installed firmware. Keep a backup of any firmware
and card data you may want to restore.

## Preparing the microSD card

Use a FAT32 microSD card; the example volume name here is `QPICTURES`. Formatting
erases a card, so back up existing content first and select the correct device in
your operating system's disk utility. The root can contain:

```text
QPICTURES/
  pic/                    24-bit BMP photographs
  quotes/00.txt           passages for 00:00-00:59
  ...
  quotes/23.txt           passages for 23:00-23:59
  clock.txt               page interval, for example 15
  orient.txt              landscape or upright
  style.txt               colors and display options
  greet.txt               optional daily greeting
  welcome.txt             optional startup welcome
  timezone.txt            saved time zone
  utc.txt                 firmware-managed UTC initialization marker
  slot.txt, greetday.txt  firmware-managed state
```

Most settings can be created through the serial console; do not copy an old
`utc.txt` marker to initialize a clock. After building your own quote package
and photos, copy only the desired content to the card. For example, on macOS,
from the separate source checkout (replace the volume path if necessary):

```sh
mkdir -p /Volumes/QPICTURES/quotes /Volumes/QPICTURES/pic
cp -X sdcard/quotes/*.txt /Volumes/QPICTURES/quotes/
# Optional, after converting at least one photo:
cp -X sdcard/pic/*.bmp /Volumes/QPICTURES/pic/
diskutil eject /Volumes/QPICTURES
```

The quote copy overwrites files with matching names; back up the card first.
The photo command is optional and requires matching BMP files. Eject the card
before removing it and insert it into the powered-down frame. macOS may add
`._` metadata files on FAT volumes: this firmware ignores them, but the
manufacturer's stock firmware can have trouble if they are in `pic/`.

### Preparing photographs

The separate checkout's converter uses Pillow to produce both 800 × 480
landscape and 480 × 800 portrait 24-bit BMPs, using dithering for the
seven-color panel. Install Pillow into your Python environment, then run:

```sh
python3 scripts/convert_image.py my-photo.jpg --out sdcard/pic
```

By default the image is cropped to fill. `--fit` uses letterboxing;
`--focus 0.75,0.5` shifts the crop; `--no-dither` disables dithering.
The converter adds `_land` and `_port` to the filenames so the frame can
prefer the matching orientation. Copy the resulting BMPs to the card; images
cannot be uploaded through the serial console.

## Gutenberg passages and card format

The project's separate quote packer reads a user-supplied time-themed source
collection at `otherstuff/pd-time-gutenberg.txt`. That collection contains
entries from multiple sources: the packer selects only entries labeled
**Project Gutenberg**, not the whole input. It normalizes text to ASCII,
deduplicates entries, and maps phrases without a stated AM/PM to both halves
of the day. A small word filter removes some entries but is **not** a
comprehensive content or suitability review.

With that source file in place, run from the separate project checkout:

```sh
python3 scripts/pack_quotes.py
```

This overwrites `sdcard/quotes/00.txt` through `23.txt`. It creates a default
`clock.txt` only if one is missing. The generated package used on this frame
contains 5,629 rows, covering all 96 quarter-hour marks but only 256 of 1,440
individual minutes. Different inputs or revisions can produce different counts.
Missing minutes fall back to a photo when enabled and available; otherwise the
frame reports that no passage is available.

Each ASCII line in `quotes/HH.txt` has five pipe-separated fields:

```text
MM|time phrase|full passage|title|author
```

For example, an illustrative row in `quotes/11.txt` could be:

```text
15|quarter past eleven|At a quarter past eleven the clock chimed.|Example|Example Author
```

The time phrase must appear in the passage for highlighting. Review all
material before use: the source collection describes screening under Canadian
public-domain rules, which does not establish rights everywhere. Copyright,
translation rights, edition terms and reuse rules vary by jurisdiction and
use. Check the original work and edition individually; Gutenberg availability
alone is not a blanket worldwide permission.

## USB serial and time setup

On macOS, connect the frame, find the appropriate `/dev/cu.usbmodem...` device,
then open it at 115200 baud:

```sh
ls /dev/cu.usbmodem*
screen /dev/cu.usbmodemYOURPORT 115200
```

Replace the example device name with the actual one. Press Return for a prompt;
type `help` or `help time` for available commands. Exit `screen` with
Control-A, then K, and confirm. Only one program can use the port at a time.

To synchronize from the computer, install pyserial into your Python environment
and run the helper from the separate source checkout, with `screen` closed:

```sh
python3 scripts/sync_time.py
# Optional: repeat every 60 minutes
python3 scripts/sync_time.py --every 60
```

The helper sends UTC and waits for confirmation. Use `--port` to select a
specific device if automatic detection finds the wrong one. A writable card is
required to save the UTC initialization marker. A new RTC battery maintains
time after power loss but does not set the clock by itself. After upgrading
from firmware 0.13.0 or earlier, synchronize once even if the battery is
installed, because earlier versions stored local time.

Local `time` and `sync` commands reject Eastern times that are nonexistent or
ambiguous during daylight-saving transitions; use the UTC helper or `syncutc`
instead. The RTC supports years 2001–2099. Time-zone changes preserve the
underlying instant and take effect on the next page refresh.

### More useful commands

| Command | Effect |
|---|---|
| `help` / `help pictures` | Show the console menu or a topic. |
| `time` / `rtc` | Inspect the clock or RTC. |
| `syncutc YYYY-MM-DD HH:MM:SS` | Set the actual current UTC date and time without redrawing. |
| `quotes yes` / `photos yes` | Enable literary passages or photos. |
| `photoevery 60` / `photofor 5` / `photoat 2` | Set the default hourly five-minute photo window. |
| `orient upright` | Switch to portrait layout. |
| `list` / `image name.bmp` | List card pictures or show one until the next page turn. |
| `show` | Redraw the current page. |
| `greet off` | Disable the separate daily greeting. |

## Troubleshooting

**The displayed time seems old.** The glass changes only at a refresh. Use
`status` to inspect the clock or `show` to refresh the current page.

**The clock says it is not set.** Set the full date and time over serial.
An inserted and writable microSD card is required to save the UTC marker.

**The frame refreshes between quarter-hours.** Scheduled photo windows can open
or close between interval marks. Use `photos no` for quote-only operation.

**My settings do not persist.** Check that the microSD card is present,
writable, and formatted as FAT32.

**No serial port appears.** Check the USB data cable and that the frame has
booted. If a program cannot open the port, close other serial terminals first.

**A command is delayed.** A full panel refresh takes around 35 seconds. Commands
that change the screen or card can wait in a queue until the refresh finishes.

**No passage is available.** The current collection covers every quarter hour,
not every minute. Check the local time and the corresponding hourly file, or
enable photos for fallback.

**An image looks wrong or is missing.** Check the card's `pic/` directory and
convert the image to a 24-bit BMP; the panel can display only seven colors.

**After a power loss, the clock is unset.** Check the RTC backup battery, the
writable card, and its UTC initialization marker; synchronize again if needed.

---

Built for the Waveshare PhotoPainter by Markus van Kempen.
