<img src="assets/keytide.png" width="96" alt="KeyTide icon">

# KeyTide - Piano Autoplayer

*You keep the rhythm. KeyTide finds the keys.*

A small Windows app for QWERTY virtual pianos. Originally made for Roblox pianos, it also works on websites and games that use the same key layout.

It does **not** play a song by itself: each press of `-` `=` `[` `]` types the next note or chord from your sheet. You keep the rhythm.

## Features
- Humanized timing (chord spread, uneven release, gradual tempo drift)
- Note display in keyboard letters or piano notation (C4, D#3...)
- Animated interface, streaks and levels
- Optional Auto Hide: the window tucks to the side while you play

## New in 1.6.1
- More human playing: two hands, melody lead, occasional rolled chords, natural release, warm-up and light fatigue
- Shift stays held across consecutive black keys
- Fixed: empty brackets `[]` are now invalid and removed from sheets

## 1.5.2 (Final)
KeyTide by ColorStock's / TintStock's is not officially dead, but its Owner has practically stopped active development and moved on to other things. From now on, the Owner will only fix bugs if there really is one. Thank you for playing.

- 96 theme looks (24 themes, 4 variations)
- Animated search in the Library

## New in 1.4.9
- 24 color themes (60-30-10) on their own screen
- Library buttons now animate in

## New in 1.4.8
- Library search, favorites, .txt import/export and saved position per song
- Color themes (60-30-10): Tide, Forest, Plum, Paper

## New in 1.4.0
- New layout: stage on top, Play in the center, menu at the bottom
- Smoother animations (flying notes, gliding menu marker, hover lift)
- Cached drawing and fewer wake-ups while animating

## New in 1.3.0
- Optimized drawing, lower idle CPU use and a smaller executable

## New in 1.2.0
- "What's new" screen on first launch
- Smarter human timing: reaction time, rolled chords, two-hand offsets
- Human feel setting: Tight, Natural, Loose

## New in 1.1.0
- Sheet library
- Configurable play shortcuts
- Invalid characters (`" : . , ^ ~ - =`) removed from sheets
- Back, Restart and clickable progress bar
- New animations

## Download and build
Requires Windows and MinGW-w64 (g++). Run `build.bat`, or:

```
windres app.rc -O coff -o app.res
g++ -std=c++17 -O2 -flto -s -ffunction-sections -fdata-sections -Wl,--gc-sections -municode -mwindows -static src/KeyTide.cpp app.res -o KeyTide.exe -lcomctl32 -lwinmm -lgdiplus -ladvapi32 -lshell32 -lcomdlg32
```

## How to use
1. Paste a sheet into the **Sheet** box (try [vp-sheets.arijan.dev](https://vp-sheets.arijan.dev)).
2. Click **Play**, then click on your game or website.
3. Press `-` `=` `[` `]` in time with the music. Hold to sustain, release to lift.

Keys inside `[brackets]` play together.

## Note
`^` is removed from sheets, so A#2 is not played.

## Disclaimer
Some games and servers don't allow tools that send key presses. Check the rules and use at your own risk. This project is not affiliated with Roblox or VP Sheets. Sheet music from third parties belongs to its respective owners.

## Contributing
Issues and pull requests are welcome.

## License
[MIT](LICENSE) © 2026 TintStock
