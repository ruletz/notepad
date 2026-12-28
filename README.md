# Native Notepad

Smallest/fastest standalone Win32 Notepad replacement.

- **Language:** no-CRT C (`cl /NODEFAULTLIB`, entry point `entry`, links only `kernel32.lib`,
  `user32.lib`, `gdi32.lib`; `comdlg32.dll` and `shell32.dll` loaded lazily for
  Open/Save As/Print and drag-and-drop).
- **Renderer:** CPU ASCII glyph atlas + `CreateDIBSection` 32-bit backbuffer, single `BitBlt`
  per paint; `ExtTextOutW` fallback for non-ASCII UTF-8; handles `WM_DPICHANGED` by rebuilding
  fonts/atlas at the new DPI and scaling reference-coordinate chrome proportionally.
- **Text buffer:** B-tree piece tree with SIMD (`SSE2`) lazy newline counting/finding and typing
  coalescing in the append buffer.
- **Files:** `ReadFile` under 2 MB, `MapViewOfFile` for large files (rebased to a heap buffer
  before saving so large mapped files save in place safely); newline detection is a
  lazy 64 KB prefix scan. Multi-file Open dialog (32K multiselect buffer), Open/Save As start in
  last used folder; `Ficheiro → Recarregar` (`Ctrl+R`) reloads active file from disk with dirty
  save prompt; encoding detection/preservation for
  UTF-8, UTF-8 BOM, UTF-16 LE/BE and ANSI (including mapped large files) with correct status
  labels and save encoding.
- **Startup:** `PerMonitorV2` manifest, `GetCommandLineW` custom parser (`-z` skips IFEO
  `notepad.exe` token, opens all file arguments as tabs), window shown before active-file I/O,
  DWM dark titlebar loaded lazily, restored window rect clamped to the monitor work area.
- **Editing:** tabs (drag to reorder, middle-click to close, double-click empty strip for new tab,
  right-click tab menu for Fechar / Fechar outros / Fechar todos; wheel over strip scrolls
  overflowing tabs),
  new/open/save/save as/close, undo/redo (`Ctrl+Z`/`Ctrl+Y`/`Ctrl+Shift+Z`),
  selection (drag with continuous edge auto-scroll, double-click word, triple-click line,
  Shift+arrows, Ctrl+Shift+word),
  clipboard copy/cut/paste (also Ctrl+Insert / Shift+Delete / Shift+Insert; copied line endings
  normalized to CRLF, pasted line endings normalized to the document’s style), right-click context menu,
  Ctrl+Left/Right word navigation, Ctrl+Backspace/Ctrl+Delete word deletion, blinking caret,
  bold/italic wrapping, H1/list prefixes, arrows/home/end/PageUp/PageDown keys, mouse wheel,
  Shift+wheel horizontal scroll, Ctrl+wheel/Ctrl+± zoom, status bar (Ln/Col/chars/encoding/EOL/zoom)
  with UTF-8-aware character and column counts (cached char total),
  dirty title, Find/Replace bar (`Ctrl+F` prefilled from selection, `Ctrl+H`, `F3`, `Shift+F3`
  (continue navigating even after closing the bar),
  `Shift+Enter` previous, match-case toggle, Latin-1/Portuguese accent case folding, in-field
  Ctrl+Backspace/Ctrl+V/Ctrl+A/Ctrl+C/Ctrl+X/Ctrl+Z/Ctrl+Y (field undo/redo), selection with mouse drag/double-click word/Shift+arrows/Home/End and
  Left/Right/Home/End/Delete/Ctrl+word cursor editing, Portuguese labels/placeholders; clicking
  the editor switches typing focus back to the document, clicking a field refocuses it and places
  the cursor from click x; Ctrl+F/Ctrl+H from editor selects the existing query), `F5` inserts locale time/date (Edit → `Hora/data`),
  drag-and-drop files onto the window,
  and a minimal lazy session file (debounced auto-save after edits/tab changes/window resize via
  atomic temp write, normal window rect + maximized state) that also restores word wrap, zoom,
  active tab, last folder, caret/scroll position and per-tab formatting state.
- **Menus:** clickable dark dropdown menus for Ficheiro, Editar, Ver, H1/Títulos, Listas and More,
  with standard Windows shortcuts, Alt+F/E/V or F10 menu openers, Up/Down/Left/Right/Enter keyboard
  navigation, hover highlight and Escape/outside-click dismissal; Ver includes checked toggles for
  `Quebra de linha` and `Barra de estado` (persisted in session).
- **Word wrap:** Ver → `Quebra de linha` toggle with checked menu item, word-boundary wrapping,
  caret/selection/click/Home/End/Up/Down mapping across wrapped visual rows with column preservation,
  visual-row wheel/PageUp/PageDown scrolling inside long wrapped lines, and 16 KB per-line
  render buffers so long single-line files display without truncating at 2 KB.
- **Printing:** Ficheiro → `Imprimir...` (`Ctrl+P`) uses the native Print dialog and prints
  paginated Consolas text with tab stops and long-line wrapping.
- **Scrollbar:** custom AA rounded vertical scrollbar for overflowing documents (raw or wrapped rows,
  cached visual-row totals/top mapping), horizontal scrollbar for non-wrapped long lines
  (per-tab cached max line width), proportional
  draggable thumbs, click-track paging, hover/drag highlight, synced with wheel/keys; caret
  auto-scrolls horizontally, Shift+wheel scrolls sideways.
- **Save warning panel:** full-size rectangular dark Windows 11-style ContentDialog overlay (505×200 DIP,
  dimmed background, slightly rounded bordered panel, wrapped Portuguese prompt, `Guardar`
  accent button, `Não guardar`, `Cancelar`; AA corners, mouse hover/click, Tab/arrows focus,
  Enter/Space activate and Esc cancel).
- **Parity + icon:** embedded Notepad icon resource (window/taskbar/title strip), custom
  798x784 extended dark frame, rounded active tab, scroll arrows, AA plus add-tab, spaced close X,
  caption buttons with resizing/snap support (small rounded DWM corners + border), darker chrome
  (`#202020` title strip, `#272727` menu/editor/status), Portuguese menu/toolbar
  (Ficheiro/Editar/Ver/H1/list/B/I/...), calibrated editor padding/line metrics and status bar
  separators/items (`Texto simples`, `carateres`) at 125% DPI.

Build: `cmd /c native-notepad\build.bat` → `native-notepad\notepad.exe` (~75 KB).

Current status: core editor/rendering is working; session/tab polish can be extended later.
