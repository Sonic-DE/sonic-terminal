# Sonic Terminal Release Notes

SonicDE's terminal app, with tabs, split views and profiles for working on the command line.

## Unreleased

- In Configure Toolbars, picking another toolbar from the list shows that toolbar again, and
  the lists update after you drag an action onto a toolbar.
- In right-to-left languages, the clear button in the settings dialogs' text fields points the
  right way.
- Terminals shown inside other programs, such as Ecco's terminal panel, blur what's behind them
  again when your colour scheme turns blur on.
- In terminals shown inside other programs, such as Ecco's terminal panel, Ctrl+C and other Ctrl
  keys reach the shell again instead of the program around it.
- The terminal opens maximized again if you closed it maximized with "Remember window size" on,
  and without a title bar and frame when "Remove window titlebar and frame" is on.
- You can drag tabs along the tab bar to reorder them again.
- The terminal embedded in other apps, such as the file manager, now keeps its messages in SonicDE's usual log files.
- Behind the scenes: the terminal builds without compiler warnings, and all of its messages go through SonicDE's own logging.

## 26.08.3.2 (2026-11-29)

- The terminal is now called Terminal in the application launcher, its window title and its menus
  (About, Handbook, Configure), in every language.
- With several tabs open, the tab bar now meets the terminal cleanly, with no see-through line
  between them.
- When your last session is restored at login, every tab of a terminal window shows its
  terminal again, not just the one in front; the others no longer stay see-through.

## 26.08.3.1 (2026-11-23)

- Minimizing a terminal window works again: the window stays in the taskbar and can be restored,
  instead of disappearing while the terminal keeps running in the background.
- With a global menu in use, in a panel or the title bar's menu button, the terminal's menus show
  there again.
- The terminal no longer crashes on start with some third-party application styles, such as
  Darkly.

## 26.08.3 (2026-11-10)

- The terminal now records its logs through SonicDE's unified logging system.
- The terminal window and its dialogs, such as the settings, profile editor, toolbar and shortcut editors and the
  command bar, are now drawn with QML; they look, work and are translated as before.
- The tab bar's "Use user-defined stylesheet" option has been removed.
- ZModem file transfers are no longer supported.
- Keyboard shortcuts are now saved in `konsolerc`; your existing shortcuts are moved there
  the first time the terminal starts.
- Third-party plugins built for the widget interface still load, but a `KCommandBar` they
  open themselves doesn't show.
- Other programs can now show a terminal through the `org.sonicde.terminal.app` QML module,
  including the whole terminal with its tabs and toolbars, as the Terminal Panel widget does.
- Scripts can now also reach the terminal under a SonicDE D-Bus name, `org.sonicde.terminal-<pid>`.
- With the Terminal Panel widget in a panel, opening a terminal now brings that panel out with a
  new tab, ready for typing. Commands and `--separate` still get their own window, and so does
  "Open a New Window".
- Behind the scenes: new automated checks compare the terminal's look and behaviour, and its compatibility with
  other programs and plugins, against a reference.

## 26.08.2 (2026-10-20)

No SonicDE-specific changes in this release; it brings the package up to date with upstream.

## 26.08.0 (2026-09-12)

- Fewer legacy compatibility packages are needed: the terminal no longer depends on the old Plasma and Qt 5 support libraries.
- Streamlined for SonicDE's X11 desktop: Wayland support has been removed.

## 26.04.3.2 (2026-08-26)

- The blurred terminal background works again alongside the Silver window frame's unified blur.

## 26.04.3.1 (2026-08-04)

- More of the terminal's look now uses SonicDE's Silver theme instead of Breeze.
- Behind the scenes: improved code formatting and developer tooling.
