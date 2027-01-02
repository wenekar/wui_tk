# Font API

`wui_tk` text has two font stacks. The role-based font system renders proportional and monospace scene text (`WUI_TK_OP_TEXT_RUN`). The cell-font stack renders monospace grid text for the cell grid and the pixel-space scene painter. Applications reach both stacks through the public font API, and every other font declaration is internal to `wui_tk`.

## Public Font API

The public font API is the eighteen functions in `include/wui_tk/font.h` plus the cell-style flags, cell-metrics query, and grapheme interning functions in `include/wui_tk/cell_font.h` (re-exported by `include/wui_tk/grid.h`). All mutable font state lives inside an explicit opaque `wui_tk_font_session` handle rather than process-wide globals, so independent subsystems or windows can maintain isolated font configurations, attached directories, glyph caches, and grapheme tables in one process.

### Application font API

Applications create, configure, and measure text with font sessions through eighteen functions in `include/wui_tk/font.h`. The names follow FreeType's conventions: a verb before its noun, `new` and `done` for an allocation and its release, `attach` for a registration without a handle, and a `memory` variant that borrows its buffer. Every function returns `wui_tk_status` except `wui_tk_font_done_session()`, `wui_tk_font_done_family_list()`, `wui_tk_font_begin_frame()`, and the `bool` query `wui_tk_font_needs_frame()`, and output parameters come last with an `a` prefix.

| Function | Effect |
|---|---|
| `wui_tk_font_new_session()` | Allocates a fresh isolated font session with default settings |
| `wui_tk_font_done_session()` | Tears down a session after every renderer and host borrowing it has been destroyed |
| `wui_tk_font_set_settings()` | Applies the cell family list, cell point size, hinting, antialiasing, and smoothing to a session |
| `wui_tk_font_get_settings()` | Writes the session's current settings; `cell_family` is borrowed until the next `wui_tk_font_set_settings()` or `wui_tk_font_done_session()` call |
| `wui_tk_font_get_raster_modes()` | Writes the process-static raster mode tables of the active backend (does not take a session) |
| `wui_tk_font_new_family_list()` | Allocates a sorted, duplicate-free snapshot of installed families and any families registered by the platform resolver for that session |
| `wui_tk_font_done_family_list()` | Releases a family list (does not take a session) |
| `wui_tk_font_attach_file()` | Registers a font file for the session's scene text and, where the platform allows, for the session's family resolution |
| `wui_tk_font_attach_memory()` | Registers an in-memory font for the session's scene text |
| `wui_tk_font_attach_dir()` | Registers the supported font files of a directory for the session's cell-font family resolution |
| `wui_tk_font_get_epoch()` | Writes a counter that increases whenever text measurement in the session can change |
| `wui_tk_font_begin_frame()` | Creates the session's role-based font system on demand, applies positive display scale, polls background system-font scan completion, and starts a glyph atlas frame, which empties an atlas that ran out of space ([Full glyph atlas](#full-glyph-atlas)); call once per frame |
| `wui_tk_font_needs_frame()` | Returns `true` after a frame that dropped glyphs for which the next frame start makes room ([Full glyph atlas](#full-glyph-atlas)), so the application renders another frame |
| `wui_tk_font_get_text_metrics()` | Writes the ascent, descent, line height, cap center, and baseline of a text style in device pixels |
| `wui_tk_font_measure_text_px()` | Writes the width, height, and line count of a string, with optional wrapping |
| `wui_tk_font_hit_test_text()` | Maps an x position on the first line of a string to the nearest caret byte offset and its x |
| `wui_tk_font_get_caret_x()` | Writes the caret x of a byte offset on the first line of a string |
| `wui_tk_font_fit_text()` | Writes the longest grapheme-aligned prefix of the first line of a string that fits a width, and its width |

The header also defines the cell point-size bounds that settings use.

| Macro | Value | Meaning |
|---|---|---|
| `WUI_TK_FONT_DEFAULT_SIZE_PT` | 10 | Cell point size that `cell_size_pt` at or below 0 selects |
| `WUI_TK_FONT_MIN_SIZE_PT` | 6 | Smallest cell point size that text renders at |
| `WUI_TK_FONT_MAX_SIZE_PT` | 1000 | Largest cell point size that text renders at |

`wui_tk_font_set_settings()` copies the `cell_family` string, so the caller can overwrite or free its settings as soon as the call returns. It compares each field against the session's current settings and applies only the fields that differ. A family change reloads the session's cell-font family set and increments its font generation; a size change also increments the session's font generation, because instances and cached layout that use the default size measure differently afterward. A hinting or antialiasing change reaches both the session's cell-font stack and its role-based font system. The update stages the owned family copy before it changes any configuration, so a failed allocation leaves the previous settings and epoch in place.

`wui_tk_font_get_raster_modes()` returns pointers to static `wui_tk_enum_name` tables for the active renderer. FreeType provides every hinting style and antialiasing mode on Linux and Windows. On Windows, DirectWrite lists families and locates font files for FreeType. Core Text offers `auto`, `none`, `slight`, and `full` for hinting, with the aliases `off` and `light`, and `auto`, `grayscale`, and `mono` for antialiasing. The first entry of each enum value is its canonical name and later entries with the same value are accepted aliases, so the tables work with `WUI_TK_OPT_TYPE_ENUM`, which reports the first entry per value as the UI choice. No name repeats within a table, even with different letter case. The pointers remain valid for the process lifetime and do not require release.

FreeType applies the following settings to both scene text and terminal cells when `hinting` is `auto`. It matches the resolved face, so `sans-serif` and `monospace` also qualify when they select the indicated Noto faces.

| Setting | Behavior |
| --- | --- |
| Faces and sizes | Noto Sans and Noto Sans Mono outlines at 8 through 20 device pixels per em, including 10 logical pixels at 100% through 200% scale |
| Vertical fitting | FreeType light hinting aligns the lowercase and capital heights to device pixels |
| Horizontal fitting | Upright glyphs shift by up to half a device pixel to align stems or center narrow marks. The shift stays within the side bearings and preserves advances, kerning, and caret positions. |
| Coverage | A contrast curve sharpens edges. On LCD panels each outer sample retains a quarter of its difference from the center sample to reduce color fringing. |
| Exceptions | Explicit hinting modes, monochrome rendering, icons, color glyphs, and bitmap strikes keep their existing rendering. Use `hinting = WUI_TK_FONT_HINT_NONE` for unhinted outlines. |

The adjustment runs when the renderer rasterizes a missing glyph. Both CPU and GPU renderers reuse the resulting coverage. Scene text with automatic antialiasing follows the platform LCD order near 100% scale and uses grayscale on fractional and high-density displays. Explicit LCD modes select horizontal (`rgb`, `bgr`) or vertical (`vrgb`, `vbgr`) subpixel order. On Linux, scene text and cell glyphs use the Fontconfig LCD filter even when the application specifies both hinting and subpixel order.

macOS rounds the heights of letters at some sizes but does not align their crossbars, accents, or stems with device pixels. At one device pixel per logical pixel, the toolkit aligns them itself. With `auto` and `slight`, it aligns only the horizontal strokes, so that letters keep their width and the soft edges of their stems, as FreeType light hinting does. With `full`, it also aligns the stems, which makes text sharper and its spacing less even. The fit applies to scene text and terminal cells of every font.

| Setting | Behavior |
| --- | --- |
| Vertical fitting | The baseline, the lowercase and capital heights, crossbars, and accents move to whole device pixels. Letters keep the height that macOS draws, rounded to a whole pixel, and every letter of a font uses the same heights. |
| Horizontal fitting | Applies only to `full`. Vertical stems and the ends of horizontal strokes move to whole device pixels, and the width of a letter changes by about a pixel at most. A letter keeps a small space to its neighbors. If no position allows that, it keeps its width and only shifts by up to half a pixel. |
| Stroke thickness | Applies to the strokes that the fit aligns. They follow the stem thickness of the font. Stems of up to 1.5 pixels become exactly 1 pixel thick. Thicker stems round to a whole pixel only if that changes them by at most a quarter of a pixel. |
| Layout | Advances, kerning, line heights, and caret positions keep their full precision. |
| Exceptions | Color glyphs, icons, `mono` antialiasing, and high-density displays keep the original outlines. So do joining scripts and box drawing characters, which have to meet their neighbors, and Chinese characters, kana, and Hangul, which do not share the heights of Latin letters. Terminal cells keep them when `smoothing` is on or a bold style is synthetic, and scene text when a slant is synthetic. Use `hinting = WUI_TK_FONT_HINT_NONE` for unfitted outlines. |

`wui_tk_font_attach_dir()` copies the path, resolves it at attachment time, and registers the directory's supported font files for the session's cell-font family resolution before returning. Accepted families are visible to `wui_tk_font_new_family_list()` for that session when the call returns, and a configured family provided by the directory resolves on the next family reload without another settings change. Cross-session visibility depends on the platform resolver: Fontconfig isolates attached directories per session, whereas Core Text registers font URLs at process scope until the last referencing session closes. The call initializes the session's cell-font family resolver on demand and never creates its role-based font system. Attaching the same path again is a no-op. The call returns `WUI_TK_ERR_IO` when the directory cannot be read or the backend rejects registration and `WUI_TK_ERR_UNSUPPORTED` where directory registration is unavailable; files registered before an error remain registered until session teardown.

`wui_tk_font_done_session()` releases the session's resolver slots, glyph caches, grapheme table, role-based font system, and cell-font backend state, and unregisters the application fonts that the session registered: on FreeType builds, the session's `FcConfig` is destroyed (and `src/font/fc_dl.c` calls `FcFini()` and `dlclose()` when the last Fontconfig reference across all sessions reaches zero), and on Core Text builds, process-level font URL registrations drop their reference count and unregister when no session retains them. Callers must destroy every `wui_tk_renderer` and host borrowing a session (for example via `wui_tk_renderer_destroy()` and `wui_tk_yasl_host_destroy()`) before calling `wui_tk_font_done_session()`. The caller can release borrowed memory-font buffers once `wui_tk_font_done_session()` returns. `wui_tk_app_run()` creates and destroys an owned session automatically when `wui_tk_app_desc.fonts` is `NULL`, or borrows a caller-supplied session without destroying it; callbacks query the active run's session via `wui_tk_app_fonts()`. Passing `NULL` for a borrowed font session to renderers, hosts, or audits degrades cleanly without hidden global fallback: non-text scenes render normally, `wui_tk_gpu_sync_font_atlas(ctx, NULL)` is a `WUI_TK_OK` no-op, and audits fall back to the built-in `5x7` bitmap metrics.

`wui_tk_gpu_set_font_session(ctx, fonts)` attaches a borrowed font session to a GPU context and enables shaping of pixel-space text operations (`WUI_TK_OP_TEXT_RUN` and `WUI_TK_OP_GRID_TEXT`) during `wui_tk_gpu_target_present()`, `wui_tk_gpu_target_capture()`, `wui_tk_gpu_render_offscreen()`, and `wui_tk_gpu_render_offscreen_at()`. Passing `NULL` for `fonts` detaches the session. The caller keeps `fonts` alive while it remains attached to `ctx`. The function ignores a `NULL` context.

### Font file lifetime

On Linux, each open face retains the font bytes it loaded. Replacing, overwriting, or truncating the file leaves that face usable for new text. To load an updated scene face, call `wui_tk_font_attach_file()` again without `WUI_TK_FONT_ATTACH_MERGE`. An unreadable replacement returns `WUI_TK_ERR_IO` and preserves the attached face. A cell face that opens later reads the file available at that time.

Scene text and cell grids share a read-only snapshot of each live file version across sessions and workers. The toolkit compares device, inode, length, modification time, and change time. It rejects a short read or a detected change during the copy. To publish a complete update, write a new file and rename it over the old path.

| Linux font source | Storage |
|---|---|
| Regular file smaller than 2 MiB | A copy in memory |
| Regular file from 2 MiB through 256 MiB | A private, unnamed file in `$XDG_CACHE_HOME` or the default `$HOME/.cache`. If the toolkit cannot create the copy there, it uses memory. |
| Buffer passed to `wui_tk_font_attach_memory()` | The caller owns the bytes and must keep them unchanged until the session closes. |

The first open reads the full file, even for a single glyph. The toolkit releases the snapshot when the last face using it closes. An unnamed file occupies temporary storage for the entire copy and has no directory entry. On disk, Linux can reclaim clean pages outside the active set. On `tmpfs`, the entire copy consumes RAM or swap.

### Role-based font system

Each `wui_tk_font_session` lazily owns at most one role-based font system for rendering scene text (`WUI_TK_OP_TEXT_RUN`). `wui_tk_font_attach_file()`, `wui_tk_font_attach_memory()`, and `wui_tk_font_begin_frame()` (called by `wui_tk_app_run()` and by the YASL host before each UI frame) create the session's role-based font system on first use, with system fallback enabled for the regular (weight 400), bold (700), monospace (400), and bold monospace (700) roles. Creation does not start a background system-font scan automatically; fallback glyphs resolve lazily on the calling thread on first miss, avoiding platform font-resolver startup and extra thread memory when attached fonts cover all rendered glyphs. There is no public opt-in scan function in `include/wui_tk/font.h`: system-font discovery is internal-only (`src/font/internal/font_system.h`), and applications cannot start it. When an internal scan finishes, the scan worker calls the wake function registered for that session, and the next `wui_tk_font_begin_frame()` call discards cached fallback placeholders and applies the current device pixel ratio.

Renderers and audits peek the session's role-based font system only when it already exists and never create it. Without a session or without a created role-based font system, they measure and draw logical scene text with the `5x7` bitmap font and skip pixel-space text runs ([Pixel-space text runs](#pixel-space-text-runs)). The YASL host and `wui_tk_app_run()` create the role-based font system through `wui_tk_font_begin_frame()` when a session is attached, because retained widgets measure and draw their text with it; an application that renders only cell-font text through a renderer, without a retained surface that has a font session, never pays for the role-based font system.

A role without attached faces takes its line metrics (ascender, descender, and cap-height centering) from the face that serves the capital H, which is a system fallback face for the regular, bold, monospace, and bold monospace roles of a session. Only when no face serves it does the role use the `5x7` bitmap metrics.

| Component | Steady-state behavior |
|---|---|
| Font files | Regular files use [read-only snapshots on Linux](#font-file-lifetime), `MapViewOfFile()` on Windows, and `mmap()` on other POSIX systems. Roles that use the same file and face index share a backend face within the session. |
| Glyph atlas | `wui_tk_atlas_init()` allocates a `512x512` R8 coverage atlas (growing up to `4096x4096`) and defers allocating the RGBA8 plane until a color or subpixel glyph requires it; atlas growth rescales cached glyph UVs in place and increments the role system epoch, and per-plane dirty rectangles drive sub-region GPU uploads. Measurement never packs glyphs: it calibrates a new size's cap metrics from an `H` rasterized into scratch memory, so measuring new families and sizes never consumes atlas space; shaping for drawing packs glyphs ([Full glyph atlas](#full-glyph-atlas)) |
| Per-session Fontconfig (`src/font/fc_dl.c`, `backends/freetype/face.c`, `backend_ft.c`) | On FreeType builds, `src/font/fc_dl.c` manages a single process-level reference-counted `dlopen()` handle for `libfontconfig.so.1` (`libfontconfig.1.dylib` on macOS) while each session loads an isolated `FcConfig *` via `FcInitLoadConfigAndFonts()` and destroys it via `FcConfigDestroy()`; `backend_ft.c` acquires `FcConfig *` transiently for family, fallback, and OS-preference queries (batching multi-family CSS lists); the background system-font scan is internal-only and does not expose a public opt-in function, and `wui_tk_fc_release_ref()` calls `FcFini()` and `dlclose()` (plus `malloc_trim(0)` on glibc) when the last Fontconfig reference across all sessions drops to zero |
| Word-shaping cache | A lazily allocated `20.4 KiB` (20,848-byte) two-way set-associative cache per role font system, gated by a two-hit admission filter and invalidated on `shape_epoch` changes, caches shaped short words, keyed by role or family chain, so repeated UI labels bypass HarfBuzz shaping |

`wui_tk_font_attach_file()` and `wui_tk_font_attach_memory()` add faces to the session's role-based font system. A face attached without `WUI_TK_FONT_ATTACH_MERGE` becomes the primary face of its role and replaces every face attached to that role before it; a merged face extends the role's chain. A code point in a face's `exclude_ranges` falls through to the next face of the chain, which is how an icon font merged after a text face serves the icon code points. Attached faces remain registered until `wui_tk_font_done_session()`. A memory font is borrowed, so its bytes must remain valid until that call.

An attached file also becomes resolvable by family name in the session's cell-font stack where the platform resolver supports single-file registration. On systems with Fontconfig, FreeType adds attached files and directories to the session's `FcConfig *` with `FcConfigAppFontAddFile()` and `FcConfigAppFontAddDir()` under the fontconfig query lock, keeping each session's registered families isolated from other sessions. The Core Text backend maintains a process-level reference-counted URL table paired with each session's attached URL list and per-session `CFNotificationCenter` observer, unregistering a URL when the last session referencing it closes. On Windows, the DirectWrite collection lists installed families. Attaching a file or directory does not register it with DirectWrite. Cell-font text cannot use memory fonts, because Fontconfig and Core Text resolve families from files.

`wui_tk_font_get_epoch()` sums the session's font generation, its role system epoch (faces, display scale, raster settings, family chain resets, and atlas growth and reclaims), and its role system fallback epoch (system fallback faces that become available). The sum starts at 1 for a fresh session and increases whenever any component changes. Retained surfaces watch a layout epoch instead (`wui_tk_font_get_layout_epoch()` in `src/font/spi/text.h`), which omits display scale switches and atlas growth and reclaims: those re-rasterize glyphs but leave the measurements at each device pixel ratio unchanged, because the text helpers measure at the ratio of their style rather than at the ratio of the role-based font system.

#### Full glyph atlas

The glyph atlas does not perform per-glyph eviction. When a glyph that fits the maximum atlas size cannot fit in an atlas that has reached that limit, the role-based font system marks the atlas overflowed and returns the glyph for that layout with its advance but without a bitmap (`WUI_TK_GLYPH_DROPPED`), without caching it, so the glyph bakes again once space exists. Emptying the atlas (a reclaim) releases every baked glyph and grid cache entry, keeps each size bucket's metrics and glyph table capacity, resets the atlas to its initial size, and increments the role system epoch, which invalidates every atlas coordinate and UV that earlier layouts returned. A glyph bitmap larger than the maximum atlas size (`4094` pixels on a side with padding) is never drawn; its cached entry keeps the advance, so later glyphs keep their positions, and the renderers count it as dropped.

A frame starts at each `wui_tk_font_begin_frame()` call, and the session reclaims the atlas at most once per frame. A pixel-space text run renderer ([Pixel-space text runs](#pixel-space-text-runs)) reclaims the atlas when one of the run's own glyphs cannot fit, the atlas had space when the run started, and no reclaim happened yet in the frame; it then shapes the run again once. `wui_tk_font_begin_frame()` reclaims an atlas that overflowed in the previous frame, before any layout of the new frame, with two exceptions:

- When a glyph cannot fit after a frame reclaim, the glyphs of that frame exceed an empty atlas. The atlas is then saturated: `wui_tk_font_begin_frame()` keeps it full for as long as each frame drops only glyphs that frames dropped since the atlas was emptied, because a reclaim would only rasterize the glyphs that fit again, change the epoch, and drop the same glyphs. The session records the keys of up to 192 dropped glyphs in a fixed table, so a retained partial repaint, which shapes only the runs that touch its damage and drops a subset of the known glyphs, keeps the atlas as well; beyond 192 glyphs, a frame keeps the atlas when it drops the same glyphs as the previous frame, compared by count and an order-independent sum of glyph keys. An unchanged oversized frame, fully or partly repainted, therefore stops changing the epoch after its first frames: a retained CPU surface stops repainting, and the GPU stops staging glyphs.
- A frame that does not drop any glyph, such as one that lays out nothing or only cached glyphs, keeps the state as it is.

A saturated atlas stays full when the text that filled it goes away: the remaining text keeps dropping known glyphs, so it stays incomplete until a frame drops a glyph that no frame dropped since the atlas was emptied, or a display scale or raster settings change empties the atlas.

A frame that drops glyphs for which the next frame start makes room, such as glyphs of new text while the atlas is saturated or of a run that finds the atlas already full, renders its text incomplete. `wui_tk_font_needs_frame()` then returns `true` until the next `wui_tk_font_begin_frame()` call, and `wui_tk_app_run()` and the YASL host (`wui_tk_yasl_ui_frame_done()`) render another frame with full damage when it does, so the text completes without other input. After a frame whose drops leave the atlas saturated, the function returns `false`, so an oversized frame does not make an application render frame after frame.

The limit of one reclaim per frame keeps frames from evicting each other's glyphs: without it, two runs that each fit an empty atlas, but not together, would reclaim it for each other in every frame.

| Case | Result |
|---|---|
| Measurement of a new family, size, or style | Never packs a glyph; cap metrics come from a scratch raster |
| A drawn glyph that cannot fit in the full atlas | The text run renderer reclaims the atlas and draws the glyph in the same layout, unless the frame has already reclaimed the atlas or the atlas was full before the run; otherwise the glyph is missing in that frame, `wui_tk_font_needs_frame()` returns `true`, and the next frame reclaims the atlas, unless the atlas is saturated and the frame dropped only known glyphs |
| Frames whose glyphs exceed the empty atlas | Draw the glyphs that fit after one reclaim; the rest are dropped and counted, and later unchanged frames keep the atlas and the epoch (`tests/render/text_run_test.c`, case `atlas-saturation`) |
| A retained partial repaint of a saturated frame | Drops a subset of the known glyphs, so the atlas and the epoch stay (case `atlas-partial-repaint`) |
| New glyphs while the atlas is saturated | Missing in their first frame; `wui_tk_font_needs_frame()` returns `true`, and the next frame reclaims the atlas |
| A glyph bitmap larger than the maximum atlas size | Never drawn; advance preserved; counted as dropped |
| A caller that never calls `wui_tk_font_begin_frame()` after creating the font system | All drawing is one frame: the renderers reclaim a full atlas once, and glyphs that cannot fit after that are dropped |

### Text measurement

The five text helpers measure text with a `wui_tk_font_text_style`, a zero-initializable descriptor of a CSS font-family list, a fallback role, a size, a CSS weight, a slant, and a device pixel ratio. Every length that a helper takes or writes is in device pixels. A helper creates the session's role-based font system on first use, so applications call the helpers from the main thread.

| Field | Meaning | Zero value |
|---|---|---|
| `family` | Comma-separated CSS `font-family` list; quoted and unquoted names, case-insensitive | The faces of `role` |
| `role` | Role whose faces serve code points that no listed family covers | `WUI_TK_FONT_REGULAR` |
| `weight` | CSS weight in [0, 1000]; 600 or more selects `WUI_TK_FONT_BOLD` for the regular role and `WUI_TK_FONT_MONO_BOLD` for the monospace role | 400 |
| `italic` | Selects italic faces of the listed families | Upright |
| `size_px` | Font size (em height) in device pixels, at most 2048 logical pixels | 13 logical pixels |
| `device_pixel_ratio` | Device pixels per logical pixel | 1 |

The role-based font system works in logical pixels and keeps the device pixel ratio that `wui_tk_font_begin_frame()` applies, because its glyph atlas stores bitmaps for that ratio only, and its FreeType rasterizer selects LCD subpixel antialiasing only at a ratio of about 1 and grayscale antialiasing at higher ratios. A helper therefore never changes that ratio: it divides device-pixel inputs by the style's ratio on entry and multiplies logical results by the same ratio on return. Shaped advances scale linearly with size, so a style at twice the ratio and twice the device-pixel size measures twice as wide. Metrics snap to the device pixels of the style's ratio: the font system caches the vertical metrics of each size per ratio and computes them at that ratio, including the rounding of the ascent and baseline and the cap-height calibration glyph, which it rasterizes with the antialiasing of that ratio without packing it into the atlas. A helper therefore returns the same results for a style whichever ratio the last `wui_tk_font_begin_frame()` call applied, so windows with different ratios can share a session, and a window can measure before its first frame or between the frames of another window. A style passes the ratio of the window that draws its text, so that the measured baselines match the drawn text. A ratio switch drops the cached metrics of every ratio together with the atlas, and the next measurement at each ratio computes the same values again.

| Result | Definition |
|---|---|
| `ascent_px`, `descent_px` | Distances from the baseline to the ascender and descender lines of the style's primary face |
| `line_height_px` | Line advance that measurement and wrapping use: the font size |
| `baseline_px` | Distance from the line top to the baseline, placed so that capital letters center on the line |
| `cap_center_px` | Distance from the line top to the vertical center of capital letters |
| `width_px`, `height_px`, `line_count` | Widest line advance, line count times line height, and line count after line feeds and wrapping |

Wrapping breaks lines at spaces, and inside a word that is wider than the wrap width. `wui_tk_font_hit_test_text()`, `wui_tk_font_get_caret_x()`, and `wui_tk_font_fit_text()` operate on the first line of a string: the bytes before the first line feed, without trailing carriage returns. Their caret positions lie on extended grapheme cluster boundaries (UAX #29), so an offset never lands inside a UTF-8 sequence, between a base letter and its combining mark, or inside an emoji sequence. A caret position accumulates the advances of the preceding code points in logical order, and a ligature glyph shares its advance evenly among the grapheme clusters that it covers, so a caret can stop inside "fi". Hit testing selects the nearer of the two surrounding boundaries, and an offset inside a grapheme cluster selects the start of that cluster.

#### Family chains

A style with a nonempty family list, or with an italic slant, measures through a family chain: an ordered list of faces resolved from the family list, followed by the faces of the fallback role for code points that none of them covers. The role chain includes the role's attached faces, the cross-role fallback (bold to regular, monospace to regular), and system fallback, so a family chain covers every script that the role covers. A style without a family list and without an italic slant bypasses family-chain resolution and measures through its role chain directly.

Each listed family resolves in two steps. A named family first matches the faces that the application attached to the session (by the face's family name, preferring the requested slant and then the nearest weight), so memory fonts and bundled fonts resolve without the platform. Otherwise the platform family lookup returns an installed face file and face index, which `wui_tk` maps once and shares with every chain that resolves to the same face. A family that does not resolve is skipped, and a list with no resolved family measures with its fallback role. Generic families resolve to the platform's defaults.

| Platform | Family lookup | Generic families |
|---|---|---|
| Linux and other FreeType builds | Fontconfig `FcFontMatch()` with the session's own `FcConfig` (including attached files and directories); a named family resolves only when the match carries that family name, so a Fontconfig substitute does not count | `serif`, `sans-serif`, `monospace`, `cursive`, `fantasy`, `emoji`, and `math` pass through to the Fontconfig aliases; `system-ui`, `ui-sans-serif`, and `ui-rounded` select `sans-serif`; `ui-serif` selects `serif`; `ui-monospace` selects `monospace` |
| macOS Core Text | `CTFontDescriptorCreateMatchingFontDescriptors()` with the family name mandatory, choosing the face nearest the requested slant and weight; the face's file URL and its index in a `.ttc` collection (matched by PostScript name) open the face, and color glyph fonts rasterize to the RGBA8 atlas | `system-ui` selects the system UI font; `sans-serif` Helvetica, `serif` Times, `monospace` Menlo, `cursive` Apple Chancery, `fantasy` Papyrus, `emoji` Apple Color Emoji, `math` STIX Two Math |
| Windows DirectWrite | The family list and `IDWriteFontCollection::FindFamilyName()` share the system collection from `dwrite.dll`. Enumeration prefers the user's locale, then US English, then the first available name. `GetFirstMatchingFont()` selects a face. The local font file loader returns the file path, and the font face returns its collection index | `system-ui` Segoe UI, `sans-serif` Arial, `serif` Times New Roman, `monospace` Consolas, `cursive` Comic Sans MS, `fantasy` Impact, `emoji` Segoe UI Emoji, `math` Cambria Math |

The Core Text and DirectWrite backends also implement per-code-point system fallback for the role chains: Core Text through `CTFontCreateForString()` with the system UI font as the base, which opens PingFang and other fonts with `hvgl` outlines from their file because Core Text refuses their bytes, and DirectWrite by probing the script families that Windows ships with `IDWriteFont::HasCharacter()`. A lookup by code point alone returns a proportional face, so the monospace roles try the face of the `monospace` generic family first on every platform. On every platform, the role-based font system records each code point, weight, and slant for which system fallback does not find a face in a fixed 128-entry table inside the font system, so text with an uncovered code point does not repeat the platform lookup (up to 23 DirectWrite family probes) on every layout. Attaching a font, clearing the font system, resetting the family chains after a font directory attachment, and discarding missing-glyph placeholders after the background system-font scan empty the table, so the next layout queries the platform again.

A family chain applies synthetic styles when rasterizing glyphs (the FreeType backend only): an oblique slant for an italic request on an upright face, and emboldening for a weight of 600 or more on a resolved family face lighter than 600. Synthesis never changes advances, so measurement does not depend on it.

**Variable fonts (as of 2026-12-28):** A face index encodes the collection index in bits 0-15 and, for a variable font, 1 plus the named instance in bits 16-30. Fontconfig returns this encoding on Linux, and the Core Text lookups produce it on macOS by selecting the named instance nearest to the variation that Core Text reports. Both backends apply the instance to rasterization and to HarfBuzz shaping, so a family that ships as a single variable font, such as the macOS system UI font `SFNS.ttf` behind `system-ui`, measures and renders at the requested weight. The DirectWrite lookup does not return a named instance, so on Windows `wui_tk` opens a variable font of an installed family at its default instance for every requested weight. That font measures with the same advances at weight 700 as at weight 400, and the FreeType rasterizer emboldens its glyphs synthetically when the default instance is lighter than 600.

| Limit | Value | Reason |
|---|---|---|
| Family chains per font system | 16, evicted in least recently used order | Bounds faces, size buckets, and lookups under unbounded family churn |
| Resolved faces per chain | 8, from at most 16 listed families | Bounds a single chain |
| Normalized family list | 255 bytes; later families are ignored | Fixed-size chain key without allocation |
| Family face source slots | Indexes below 256; a family face without a free slot below 256 leaves its family unresolved | The word-shaping cache stores 8-bit chain IDs and source indexes |

A chain is cached under its normalized family list, weight, slant, and fallback role, so a repeated style finds its chain without allocation. Normalization lowercases each entry, collapses its whitespace, removes its quotes, and joins the entries with the byte `0x1F`, which no accepted entry contains, so the quoted name `"Foo,Bar"` and the two-entry list `Foo,Bar` select different chains; an entry that contains `0x1F` is ignored. A cached chain owns its size buckets and baked glyphs, and the word-shaping cache keys every entry by the chain ID, so two chains never return each other's shapes. Evicting a chain purges its word cache entries, releases its face references, and returns dead source slots for reuse by the next family face; a new face generation invalidates stale `wui_tk_font_face` handles of the slot's previous occupant. Attaching a font or a font directory resets every family chain, because a new face can match a family that resolved to a different face earlier. After the first call for a style warms its chain, size bucket, scratch buffers, and word cache entries, repeated helper calls do not allocate on the heap (`tests/font/test_font_text_alloc.c` counts allocations on glibc).

### Pixel-space text runs

`wui_tk_scene_add_text_run_px()` (`include/wui_tk/scene.h`) records a proportional text run as a pixel-space `WUI_TK_OP_TEXT_RUN` op. Its `wui_tk_scene_text_style` contains the measurement style fields in device pixels plus a color, a line height, and a wrap width; the scene copies the family list and the text into its text buffer and stores the style in an internal record that the op's `data_offset` indexes. The scope hash of the op covers every style field, the family list, and the text by content and length, so damage tracking and retained scene caches see any change, while a run whose content is unchanged hashes equally when an earlier run changes length.

| Field | Meaning | Zero value |
|---|---|---|
| `family`, `role`, `weight`, `italic` | As in `wui_tk_font_text_style` | The faces of `WUI_TK_FONT_REGULAR`, weight 400, upright |
| `size_px` | Font size in device pixels, at most 2048 (`WUI_TK_SCENE_TEXT_MAX_SIZE_PX`) | None: `wui_tk_scene_add_text_run_px()` rejects 0, because the 13 logical pixels selected by a zero size in `wui_tk_font_text_style` do not map to a single device-pixel size; a caller measures and draws with the same device-pixel size |
| `line_height_px` | Distance between consecutive line tops; a value above the font size adds half of the difference above each line (CSS half-leading) | The font size |
| `wrap_width_px` | Wrap width with the rules of `wui_tk_font_measure_text_px()` | No wrapping |
| `color` | Text color; color glyphs take its alpha | Transparent, which does not record an operation |

The run's bounds are its layout box: the first line box starts at the top-left corner, and lines start at the left edge. Its ink box extends the bounds by the font size, rounded up, on every side; scene damage, the grid planner, and both renderers use the ink box, and the renderers clip the glyphs to it, so damage tracking covers every drawn pixel. A caller sizes the bounds with `wui_tk_font_measure_text_px()` at the device pixel ratio that the session's frames use.

The CPU renderer (`wui_tk_render_scene_cpu_clipped()`, `src/render/cpu/scene_paint.c`) and the GPU frame builder shared by Vulkan and Metal (`src/render/gpu/grid_build.c`) shape a run through the session's role-based font system with an internal font SPI, `wui_tk_font_shape_text_run_px()` (`src/font/spi/text.h`). The SPI divides device-pixel lengths by the font system's device pixel ratio, the one that `wui_tk_font_begin_frame()` applied, and never changes that ratio, so glyph bitmaps rasterize at the device-pixel size and LCD antialiasing remains limited to a ratio of about 1; it returns integer device-pixel glyph positions and an atlas snapshot taken after shaping, because shaping can grow or reclaim the atlas and free the previous pixel planes. Both renderers skip a run without a font session or without its role-based font system. The centering audit and the scene lint (`wui_tk/audit.h`) measure a run the same way, in the device pixels of the scene with the run's family list, weight, slant, line height, and wrap width, through `wui_tk_font_shape_text_run_arena()`, and do not report any glyphs for a run that the renderers skip.

| Glyph kind | Atlas data | CPU blit | GPU staging (`B8G8R8A8_UNORM`) |
|---|---|---|---|
| Coverage | R8 plane | Text color blended by coverage | `coverage << 24` |
| Subpixel (`WUI_TK_GLYPH_SUBPX`) | RGBA8 plane, `[R, G, B, luma]` per texel | Per-channel blend of the `R`, `G`, and `B` bytes; the luma byte is dropped | `0xFF000000 \| R << 16 \| G << 8 \| B`, so the texture reads `[B, G, R, A]` bytes and the shader sees `R`, `G`, `B` |
| Color (`WUI_TK_GLYPH_COLOR`) | RGBA8 plane, straight-alpha `[R, G, B, A]` | Premultiplied composition with the alpha scaled by the text color's alpha | Premultiplied `A << 24 \| R*A << 16 \| G*A << 8 \| B*A` (each product divided by 255) |

The GPU builder caches a run's glyphs in its own atlas under the `SPACE_PROP` key space: the ID packs the glyph's rectangle in the role-based atlas, and the version is a cache key that the SPI returns with the layout, the session's process-unique ID in the upper 32 bits XORed with the session epoch read after shaping. Within one session and epoch a rectangle always contains the same bitmap, and every reclaim, growth, settings change, or face change increments the epoch. Each session has its own atlas, whose rectangles contain different bitmaps at equal epochs, and one GPU context can draw frames of several sessions (`wui_tk_gpu_grid_frame.fonts`), so the session ID keeps their entries apart. A cached entry therefore never shows a stale or foreign bitmap while session IDs and epochs stay below 2^32, and an unchanged scene does not stage any texels. The glyph instances use the existing alpha, subpixel, and color shader modes. The cell-grid frame renderer (`src/render/grid/draw.c`) mixes the session epoch into the UI font version of a retained CPU surface, so the surface repaints its UI scene after any change that the epoch reports, even when the scene itself is unchanged. Rendering an unchanged text run scene again on the CPU or building it again for the GPU does not allocate on the heap (`tests/render/text_run_alloc_test.c` counts allocations on glibc).

Built-in retained widgets record their text as pixel-space text runs on a surface with a font session (`wui_tk_surface_set_fonts()`), in the font that their CSS font properties select, and custom widgets do the same with `wui_tk_paint_text_run()`; [Text and fonts](ui-library-state.md#text-and-fonts) describes the measurement modes and per-frame host calls. Repainting unchanged proportional widgets does not allocate on the heap (`tests/ui/text_font_alloc_test.c`).

### Cell-grid font API

The cell grid and the pixel-space scene painter describe text with `wui_tk_grid_font`, a plain descriptor of two numbers in `include/wui_tk/types.h`, paired with a borrowed `wui_tk_font_session *` instead of a font instance handle.

| Field | Meaning |
|---|---|
| `size_pt` | Point size. At or below 0 selects the session's current configured default, and the resolved size clamps to the supported point-size range |
| `scale_120` | Display scale in 1/120 units. 0 selects 120 (1.0x) |

Each `wui_tk_font_session` owns an internal descriptor resolver shared by cell-metrics queries, grid painting, and scene painting for that session. The resolver initializes the session's cell-font backend on demand, normalizes the descriptor before each lookup, refreshes a stale instance, and keys an 8-slot LRU of retained instances by the normalized point size and scale. Eviction releases the retained reference, and `wui_tk_font_done_session()` releases every retained reference before the instance list frees, so a caller retains the descriptor while drawing and never manages instance lifetimes.

`wui_tk_grid_get_cell_metrics()` writes the cell dimensions, baseline, and raster pixel size of the resolved font in a session, and `wui_tk_grid_intern_grapheme()` interns a multi-code-point grapheme into a 32-bit cell text value owned by that session. Both live in `include/wui_tk/cell_font.h` (included by `include/wui_tk/grid.h`) regardless of `WUI_TK_ENABLE_CELL_GRID`.

| Function | Contract |
|---|---|
| `wui_tk_grid_get_cell_metrics(session, font, ametrics)` | Writes the resolved metrics for `session`. `WUI_TK_ERR_INVALID_ARG` for a `NULL` `session` or `ametrics`, `WUI_TK_ERR_OUT_OF_MEMORY` on allocation failure, `WUI_TK_ERR_UNSUPPORTED` when metrics are unavailable. Call on the main thread between frames |
| `wui_tk_grid_intern_grapheme(session, cps, len)` | Returns a 32-bit cell text value valid until `wui_tk_font_done_session(session)` or a grapheme table reset in `session`. Returns 0 when `cps` is `NULL` or `len <= 0`, returns `cps[0]` when `len == 1`, `session` is `NULL`, or allocation fails, and returns identical handles for identical multi-code-point sequences within a grapheme epoch of `session`. Runs concurrently, including inside `read_row` |

Interning keeps existing IDs stable when a session's table fills: a lookup runs before the capacity check, and only a new sequence triggers the single reset that retires every previous ID in that session. A grapheme handle keeps the intern epoch in its cell-cache glyph ID, so tiles of a retired handle cannot serve a recycled one.

`wui_tk_grid_cell.style` carries `WUI_TK_CELL_STYLE_*` flags: bold and italic select the face variant, emoji and text request a presentation, and wide rasterizes the glyph two cells wide.

#### Row adapters

The renderer never calls into the terminal: the adapter fills resolved cells and the renderer owns row walking, shaping, and glyph fetching.

| Callback | Contract |
|---|---|
| `read_row(source, fonts, row, c0, c1, out_cells)` | Fills `out_cells[i]` with the resolved cell of column `c0 + i`, passing `fonts` to `wui_tk_grid_intern_grapheme()` for any multi-code-point clusters. Required. Independent calls run concurrently, including for the same row |
| `line_size(source, row)` | Row scaling mode. `NULL` selects `WUI_TK_LINE_SINGLE` |
| `row_key(source, row)` | Key for the row's contents, line size, and row-local paint state. Required. 0 forces a repaint |

A single-width row has `cells.x` columns and a double-width or double-height row has `max(1, cells.x / 2)`. The adapter resolves policy into the cells: selection, reverse video, and cursor colors and marks. A wide glyph occupies a `WUI_TK_CELL_WIDE` head followed by a `WUI_TK_CELL_WIDE_TAIL` cell that carries the head's text and style and its own colors. A cell hidden by conceal or blink policy carries `WUI_TK_CELL_BLANK` and keeps its underlying code point and style, so shaping keeps its context while the renderer suppresses the glyph.

`WUI_TK_CELL_SHAPE_BREAK` starts a new shaping segment before the marked cell. The adapter sets it when the source foreground or background changes between adjacent columns, before applying selection, reverse video, or cursor colors, so the renderer shapes each source-colored run as a whole.

The internal row walk in `src/render/grid/walk.c` reads the requested column range first and expands outward in bounded chunks only when an edge cell belongs to an intersecting shaping segment or starts on a wide tail, shapes each intersecting segment as a whole, and restricts output to the requested range. It batches background-only cells into run emissions, eligible unshaped ASCII runs into text emissions, and eligible uniform-color shaped spans into span emissions, with a per-cell fallback whenever a batch cannot continue. Paint workers reserve the thread row buffer and shaping scratch with the internal reserve call, and a failed row-buffer growth reports back to the renderer, which leaves the history incomplete so the next frame repaints the affected rows.

## Internal Font Subsystem

Cross-module core plumbing lives in vetted narrow SPI headers under `src/font/spi/`; private font internals live under `src/font/internal/`. None of these headers is installed, and none of their functions carries `WUI_TK_EXPORT`. Core modules (`render`, `ui`) include only `src/font/spi/` across the module boundary, while `font` implementation files and font tests include `src/font/internal/`.

| Header | Contents |
|---|---|
| `src/font/spi/atlas.h` | Shared font system peek and glyph atlas upload SPI (`wui_tk_glyph_atlas`, `wui_tk_font_get_atlas()`, `wui_tk_font_atlas_mark_uploaded()`) for `render` |
| `src/font/spi/text.h` | Proportional text shaping and cap-metric prewarming SPI (`wui_tk_shaped_glyph`, `wui_tk_font_shape_run_arena()`, `wui_tk_font_prepare_cap_metrics()`) for `ui/audit.c` |
| `src/font/spi/cell.h` | Cell-font instance, glyph, style-flag, and glyph-cache SPI (`wui_tk_grid_font_resolve()`, `wui_tk_glyph`, `wui_tk_glyph_cache_fetch()`, `wui_tk_glyph_cache_shape_segment_notiles()`) for `render` |
| `src/font/internal/session.h` | Per-session state container (`struct wui_tk_font_session`): monotonic session ID, role system, resolver slots, grapheme table, glyph cache, tile LUT, hinting state, and lazy backend pointer |
| `src/font/internal/mutex.h` | Platform mutex wrapper (`wui_tk_font_mutex`) shared across font internal headers |
| `src/font/internal/font_system.h` | Role-based font system: face handles, source descriptors, metrics, shaping, measurement, descriptor-based family chain measurement and caret queries (`wui_tk_font_desc`), and grid glyph fetches |
| `src/font/internal/cell_font.h` | Cell-font stack internals: instance acquisition, raster planes, backend and thread control, and family and size configuration |
| `src/font/internal/style.h` | Compile-time assertion aligning `wui_tk_grid_style_flag` with `wui_tk_font_style_flag` |
| `src/font/internal/cell_resolver.h` | Internal teardown and test hooks for the per-session descriptor-to-instance resolver |
| `src/font/internal/shared.h` | Creation, wake registration, and destruction for a session's role-based font system |
| `src/font/internal/glyph.h` | Glyph, tile, and run cache structures of an instance, each carrying a back-pointer to its owning `wui_tk_font_session` |
| `src/font/internal/backend.h` | Platform backend interface for cell-font rendering and run shaping |
| `src/font/internal/fc_dl.h` | Reference-counted dynamic Fontconfig loader (`dlopen()` / `dlclose()`) shared by FreeType font modules |
| `src/font/internal/freetype.h` | FreeType cell-font backend internals: per-session `wui_tk_ft_session`, 4-slot session-keyed worker TLS (`wui_tk_ft_tls_slot`), face slots (`wui_tk_ft_face_slot`), Fontconfig queries, fallback scanning, and HarfBuzz run shaping |
| `src/font/internal/layout.h` | OpenType GSUB/GPOS layout reach analysis (`wui_tk_font_layout`) for fast shaping bypass in cell runs |
| `src/font/internal/shaping.h` | Shared HarfBuzz shaping helper (`wui_tk_cell_shape_text()`) suppressing ligatures across long `=` runs |

### Style and variant bits

A style is a `uint16_t` bitmask of `wui_tk_font_style_flag` values: bold, italic, emoji, text, and wide. A variant is the index of one of the four faces of a family, `wui_tk_font_variant`: regular (0), bold (1), italic (2), and bold italic (3). `wui_tk_font_variant_of()` computes the variant as `style & WUI_TK_FONT_STYLE_VARIANT_MASK`, so the bold and italic style bits double as the variant index.

Four bit sets share this layout: the public `WUI_TK_CELL_STYLE_*` flags of `include/wui_tk/cell_font.h`, the public `WUI_TK_GRID_TEXT_*` flags of `include/wui_tk/scene.h` (bold and italic only), the role-based font system's `WUI_TK_GRID_*` grid shaping flags, and the internal `WUI_TK_FONT_STYLE_*` flags. `src/font/spi/cell.h` and `src/font/internal/style.h` contain one `WUI_TK_STATIC_ASSERT` per pair, so a drifted bit fails the build. Renderers convert scene grid text flags with `wui_tk_font_style_of_grid_text()` instead of mapping bits by hand.

### Vocabulary

| Word | Meaning |
|---|---|
| lookup | A cache read that returns a found entry or `NULL` and never builds data. Only internal code uses `wui_tk_cache_slot_lookup()`. OpenType layout analysis in `src/font/internal/layout.h` uses the term for a different concept |
| fetch | A cache read that builds missing data and returns a borrowed pointer. `wui_tk_glyph_cache_fetch()` and `wui_tk_glyph_cache_fetch_tile()` perform fetches |
| acquire | An operation that returns an owned reference. `wui_tk_font_instance_unref()` releases one reference, and `wui_tk_font_instance_ref()` adds one |
| render | An operation that rasterizes glyphs without reading or writing the cache. `wui_tk_font_instance_render_glyph()` writes pixels into a caller-provided `wui_tk_glyph` |
| rebuild | The operation in `wui_tk_glyph_cache_rebuild()`. It reopens the face when the font generation changes, drops every cached glyph, tile, and run of the instance, and caches the ASCII and Latin-1 glyphs again |
| thread attach, thread detach | Management of per-thread backend state. `wui_tk_font_thread_attach()` initializes thread state before use, `wui_tk_font_thread_detach()` frees it, and `wui_tk_glyph_cache_thread_detach()` frees per-thread glyph cache buffers |
| cell-font handle | An opaque face handle for one font size, `wui_tk_cell_font_handle`. The backend in `src/font/internal/backend.h` creates and owns it. Each instance stores one handle in `face`, and the handle can be `NULL` |
| descriptor | A `wui_tk_font_instance_desc`, which specifies the family list, size, display scale, weight, slant, and the monospace or proportional choice. `wui_tk_font_instance_acquire()` takes one |
| slot | A storage location, with three meanings. A cache slot (`wui_tk_cache_slot`) stores one glyph or tile and publishes the buffer through an atomic pointer, with the key in the buffer header. A face slot (`wui_tk_ft_face_slot`, FreeType) stores one font file and its four variants. Variant arrays use `wui_tk_font_variant` as an index, not a slot index |
| variant | One of the four faces of a family ([Style and variant bits](#style-and-variant-bits)). Variant arrays include `wui_tk_ft_face_slot.styles[]` and `hb[]`, `wui_tk_font_instance.layouts[]`, and the Core Text `hb_face[]` and `hb_font[]` |
| style | A bitmask of `wui_tk_font_style_flag` values ([Style and variant bits](#style-and-variant-bits)). A style does not carry raw cell attributes |
| `_px` | A length in device pixels |
| `_pt` | A size in points. `WUI_TK_FONT_PT_TO_PX()` converts points to device pixels at scale 1 |
| `_120` | A display scale in 1/120 units. 120 represents scale 1, and 0 represents 120 |
| `built_*` | A snapshot value that the instance stores at its last rebuild. `built_gen` stores the font generation, and `built_fg` and `built_bg` store the tile colors. Stale checks compare these snapshots against current values |

### Ownership and lifetime

| Call | Result | Lifetime |
|---|---|---|
| `wui_tk_font_instance_acquire()` | Owned reference, or `NULL` | Valid until `wui_tk_font_instance_unref()` releases it |
| `wui_tk_font_instance_ref()` | The same pointer, one more reference | Valid until a matching `wui_tk_font_instance_unref()` call |
| `wui_tk_font_instance_unref()` | Nothing | Releases one reference. The final unref frees the instance, its caches, and its face |
| `wui_tk_font_instance_default()` | Borrowed, can be `NULL` | Valid between `wui_tk_cell_font_init()` and `wui_tk_font_done_session()`. `NULL` before initialization or after initialization fails |
| `wui_tk_font_instance_metrics()` | Borrowed | Valid for the lifetime of the instance. A rebuild updates the values in place |
| `wui_tk_glyph_cache_fetch()` | Borrowed glyph | [Glyph and tile pointers](#glyph-and-tile-pointers) |
| `wui_tk_glyph_cache_fetch_tile()` | Borrowed pixels, or `NULL` | [Glyph and tile pointers](#glyph-and-tile-pointers) |
| `wui_tk_glyph_cache_shape_segment()` | A `wui_tk_glyph_span` passed to `emit` | Valid only during that `emit` callback |
| `wui_tk_font_instance_render_glyph()` | Fills a caller-owned `wui_tk_glyph` | Allocated planes remain valid until `wui_tk_glyph_release()` frees them. Later renders into the same glyph reuse the planes |
| `wui_tk_font_list_families()` | Owned array of owned strings | The caller frees the array and each string. `wui_tk_font_new_family_list()` wraps this call for applications |

`wui_tk_font_instance_acquire()` interns font instances. An identical descriptor reuses the existing instance while a reference exists. A cache hit rebuilds a stale instance in place and invalidates the previous glyph pointers of that instance.

`wui_tk_font_instance_default()` also rebuilds a stale instance in place. A rebuild invalidates the existing glyph pointers of the default instance.

#### Glyph and tile pointers

A fetch result comes from one of four sources:

- Thread scratch: Allocation failures return scratch storage. For `wui_tk_glyph_cache_fetch()`, code points above U+10FFFF also return scratch storage, and for those code points `wui_tk_glyph_cache_fetch_tile()` returns `NULL`. Scratch memory stays valid until the next `wui_tk_glyph_cache_fetch()` or `wui_tk_glyph_cache_fetch_tile()` call on the same thread. Because `wui_tk_glyph_cache_fetch_tile()` calls `wui_tk_glyph_cache_fetch()`, a tile fetch also overwrites scratch memory.
- A cache slot in serial mode: Refilling a slot with a new key overwrites the existing glyph in place, so existing pointers then reference the new glyph.
- A cache slot in parallel mode: Refilling a slot allocates a new buffer, and published buffers never change. Concurrent refills by several threads produce separate buffers. The replacing thread puts the replaced buffer on its deferred free list, and replaced buffers remain valid until `wui_tk_glyph_cache_flush_deferred()` or `wui_tk_glyph_cache_flush_frame()` runs on that thread.
- A primed ASCII tile: An instance rebuild frees primed tiles immediately without putting them on a deferred list.

Every rebuild retires all glyphs, tiles, and runs of an instance, and in serial mode it frees that memory immediately. Five functions trigger a rebuild: `wui_tk_glyph_cache_rebuild()`, `wui_tk_glyph_cache_begin_frame()`, `wui_tk_glyph_cache_refresh()`, `wui_tk_font_instance_acquire()`, and `wui_tk_font_instance_default()`. Fetch and shape operations never trigger a rebuild. A rebuild invalidates every earlier fetch pointer.

`wui_tk_glyph_span` cells come from run cache entries or thread scratch (`priv_run_cells`). In parallel mode, cache eviction can retire a run entry, and evicted entries remain valid until `wui_tk_glyph_cache_flush_frame()` runs. Span cells therefore stay valid through the end of the `emit` callback.

### Glyphs and cell fit

`wui_tk_glyph` stores one raster. Pixel (0, 0) sits at (`x_offset`, `y_offset`) from the pen origin, which is the left edge of the baseline. `advance` is the pen step after the glyph. `width` and `height` are the raster size, and they vary with the glyph.

A cell glyph covers its cell, so both offsets are relative to the corner of the cell. `y_offset` is the row containing the first raster row. A narrow glyph stays where the pen puts it, and the ink is not moved to the middle of its columns. The cell path keeps its centering so that cell output does not change.

`wui_tk_font_instance_render_glyph_at()` renders a glyph at `phase` quarter pixels. The glyph cache keys the phase with the code point and the style, so a phase-zero glyph and a placed glyph do not share an entry. The FreeType backend moves the outline in the 26.6 grid, and the Core Text backend moves the drawing context.

A tile is a glyph pre-blended over the current default colors. Only a glyph without color, without an x offset, and exactly one cell wide qualifies, so `wui_tk_glyph_cache_fetch_tile()` returns `NULL` for any other glyph, including a subpixel-antialiased glyph that extends past its cell.

### Font descriptors

`wui_tk_font_instance_desc` in `src/font/internal/cell_font.h` specifies the request for an instance. A zero field takes its configured default, so an all-zero descriptor gives the default instance.

| Field | Meaning | Default |
|---|---|---|
| `family_list` | Reserved for per-instance family selection. `wui_tk_font_instance_acquire()` ignores the value; pass `NULL` | `NULL`. The instance uses the configured family list |
| `size.pt` | Point size | `wui_tk_font_configured_size()` |
| `size.scale_120` | Display scale in 1/120 units | 120 |
| `weight` | CSS weight from 100 to 900 | `WUI_TK_FONT_WEIGHT_REGULAR` |
| `slant` | Base slant, one value of `wui_tk_font_slant` | `WUI_TK_FONT_SLANT_NORMAL` |
| `proportional` | Requests the natural advance of each glyph | `false`, one advance for every glyph |

A weight of `WUI_TK_FONT_WEIGHT_BOLD_MIN` or more adds `WUI_TK_FONT_STYLE_BOLD` to every glyph request of the instance, and a slant other than `WUI_TK_FONT_SLANT_NORMAL` adds `WUI_TK_FONT_STYLE_ITALIC`. The instance adds these bits to the style that the caller passes to `wui_tk_glyph_cache_fetch()`, `wui_tk_glyph_cache_shape_segment()`, and `wui_tk_font_instance_render_glyph()`. The glyph cache key stores the result, so every instance caches its own glyphs. The backend draws the face when the family has one and synthesizes it when the family does not. The Windows backend looks up only the regular face, so it always synthesizes bold and italic.

`wui_tk_font_instance_monospace()` reports the advance choice, and `wui_tk_font_instance_weight()` reports the weight.

#### One family set per session

Every cell-font instance in a session renders with one family set for that session, selected by the session's configured family list. `wui_tk_font_set_settings()` changes the session's configured family list by installing a staged copy with `wui_tk_font_set_family_owned()`, and internal font callers and tests can call `wui_tk_font_set_family()` directly. The change increments the session's font generation, so every instance in that session rebuilds at the next frame start without affecting other sessions. `wui_tk_font_instance_acquire()` never changes the configured family list, regardless of the descriptor `family_list`. An application that previews another family either switches the session's configured family list with `wui_tk_font_set_settings()` and restores it afterward or uses a separate `wui_tk_font_session`.

FreeType stores the family snapshot per session in `wui_tk_ft_session`, and each worker thread caches up to four active sessions in LRU `wui_tk_ft_tls_slot` entries keyed by monotonic `session->id`, refreshing a slot's face table whenever it observes a newer session `sync_epoch`. Core Text stores a `CTFontRef` for each variant in its own handle alongside a back-pointer to its owning `wui_tk_font_session`.

**Status (as of 2026-12-03):** Instances within a single session share that session's configured family list, so `family_list` on `wui_tk_font_instance_desc` remains reserved. Independent families can run concurrently in separate `wui_tk_font_session` handles.

### Stale checks

A font configuration change increments the font generation, `wui_tk_font_generation()`. Rebuilds occur only at frame start or between frames. The following calls check for staleness:

| Call | Checks | Action when stale |
|---|---|---|
| `wui_tk_glyph_cache_begin_frame()` | Sets the tile colors, then compares `built_gen`, `built_fg`, and `built_bg` with current values | Rebuilds the instance. Serial mode only |
| `wui_tk_glyph_cache_refresh()` | Compares `built_gen` against the current font generation | Rebuilds the instance. Serial mode only |
| `wui_tk_font_instance_acquire()` (hit) | Compares `built_gen`, `built_fg`, and `built_bg` against current values | Rebuilds the instance. Serial mode only |
| `wui_tk_font_instance_default()` | Compares `built_gen`, `built_fg`, and `built_bg` against current values | Rebuilds the instance. Serial mode only |
| `wui_tk_glyph_cache_rebuild()` | Compares `built_gen` against the current font generation | Reopens the face when stale. Always clears and repopulates the caches |
| `wui_tk_glyph_cache_fetch()`, `wui_tk_glyph_cache_fetch_tile()`, `wui_tk_glyph_cache_shape_segment()` | None | Never rebuild |
| `wui_tk_font_instance_render_glyph()` | None | Renders with the current instance face and metrics |

A fetch after a generation increment and before the next frame-start rebuild returns a glyph from the previous face. The memory remains allocated and valid, and the next frame displays the new face.

In parallel mode, `wui_tk_glyph_cache_refresh()`, `wui_tk_glyph_cache_begin_frame()`, `wui_tk_font_instance_acquire()` on a hit, and `wui_tk_font_instance_default()` do not rebuild. `wui_tk_glyph_cache_rebuild()` requires serial execution because active paint workers read cache memory, so the renderer refreshes instances before it enables parallel mode. Rebuilds skipped during a parallel window drain when parallel mode ends: `wui_tk_glyph_cache_set_parallel(false)` sweeps the instance list and rebuilds every instance whose `built_gen` lags the current font generation (a no-op before init). A family or configuration change therefore never leaves an instance stale across frames.

Tile colors are per session, and each frame defines one color pair for that session. Only `wui_tk_glyph_cache_begin_frame()` updates tiles to match the session's current colors, and a `wui_tk_glyph_span.tiles` pointer does not check tile colors.

Each frame refreshes its fonts on the frame thread before any glyph fetch. The descriptor resolver in `src/font/cell_resolver.c` calls `wui_tk_glyph_cache_refresh()` on every hit, so grid and scene painting that resolve a `wui_tk_grid_font` always see a current instance. The grid cursor band in `src/render/grid/draw.c` refreshes its instance the same way. Neither path calls `wui_tk_glyph_cache_begin_frame()`, so default-color tiles keep their colors.

`wui_tk_font_instance_cache_key()` returns an opaque key that changes whenever instance identity or the font generation changes. A key mismatch against a painted buffer means that the buffer requires a full repaint. The key is not a monotonic version number.

### Failed reopen

`wui_tk_glyph_cache_rebuild()` reopens the face of a stale instance through these steps:

1. It frees the layout analysis data of each variant.
2. It closes the previous face and sets the face pointer to `NULL`.
3. It opens a new face for the configured family at the instance size.
4. When the open succeeds, it measures the new face. A measurement failure preserves the previous metrics.
5. When the open fails, the face pointer remains `NULL`, and `wui_tk_cell_font_measure_desc()` opens, measures, and closes a temporary face. When that measurement also fails, the previous metrics remain.
6. It records the current font generation in `built_gen`, even after a failure.

An open failure permanently drops the previous face. An instance without a face renders cell-aligned symbols directly, renders ASCII characters with an internal 5x7 font, replaces other code points with replacement glyph boxes, and does not shape text.

A reopen failure does not trigger retries on later frames, because `built_gen` matches the current generation. The next generation increment triggers a new reopen attempt at the start of the next frame. The function does not return an error status.

`wui_tk_font_instance_acquire()` creates new instances with stricter error handling. It returns `NULL` when the face fails to open and the temporary measurement fails, and it also returns `NULL` when measuring an opened face fails.

### Re-entrancy

`wui_tk_glyph_cache_shape_segment()` stores scratch data in thread-local buffers: `seg_canon`, `seg_roles`, and `priv_run_cells`. A recursive call of `wui_tk_glyph_cache_shape_segment()` from inside its `emit` callback overwrites or frees active thread scratch buffers.

Segment scratch memory grows to fit the longest shaped segment on that thread. `wui_tk_glyph_cache_reserve_segment(n)` preallocates scratch capacity for `n` code points, which avoids reallocations during later shaping of up to `n` code points.

The `emit` callback can safely call `wui_tk_glyph_cache_fetch()` and `wui_tk_glyph_cache_fetch_tile()`. These fetches do not modify the run cache, `priv_run_cells`, or segment scratch memory, so earlier span cells remain valid. Glyph renders within nested fetches allocate separate planes.

A font generation increment during `emit` does not free any memory. Nested fetches do not rebuild instances, which preserves span cells and layout analysis data. Thread callbacks such as Core Text font registration can increment the generation at any time, and the next frame start completes the instance rebuild.

The rebuilding functions (`wui_tk_glyph_cache_rebuild()`, `wui_tk_glyph_cache_begin_frame()`, `wui_tk_glyph_cache_refresh()`, `wui_tk_font_instance_acquire()`, and `wui_tk_font_instance_default()`) invalidate cache data and must not run inside an `emit` callback.

### Thread affinity

| Call | Thread |
|---|---|
| `wui_tk_cell_font_init()`, `wui_tk_font_backend_shutdown()`, `wui_tk_font_done_session()` | Main thread only |
| `wui_tk_font_instance_acquire()`, `wui_tk_font_instance_ref()`, `wui_tk_font_instance_unref()` | Main thread only. Reference counts and instance lists are not locked |
| `wui_tk_font_instance_default()` | Main thread only, because it can trigger an instance rebuild |
| `wui_tk_glyph_cache_rebuild()`, `wui_tk_glyph_cache_begin_frame()`, `wui_tk_glyph_cache_refresh()` | Main thread only, outside parallel execution frames |
| `wui_tk_glyph_cache_set_parallel()`, `wui_tk_glyph_cache_flush_frame()` | Main thread only. `wui_tk_glyph_cache_flush_frame()` requires that every worker thread has joined |
| `wui_tk_font_set_family()`, `wui_tk_font_global_set_hint_style()`, `wui_tk_font_global_set_aa_mode()`, `wui_tk_font_set_configured_size()` | Main thread only, between frames |
| `wui_tk_glyph_cache_fetch()`, `wui_tk_glyph_cache_fetch_tile()`, `wui_tk_glyph_cache_shape_segment()` | Any thread in parallel mode; one thread at a time in serial mode |
| `wui_tk_font_instance_render_glyph()`, `wui_tk_font_bind_thread()` | Any thread. These functions read instance state and write only per-thread state, and they require that no rebuild runs concurrently on that instance |
| `wui_tk_font_thread_attach()`, `wui_tk_font_thread_detach()` | Calling thread only. Each thread manages its own state |
| `wui_tk_glyph_cache_flush_deferred()`, `wui_tk_glyph_cache_thread_detach()`, `wui_tk_glyph_cache_reserve_segment()` | Calling thread only |
| `wui_tk_font_generation()`, `wui_tk_font_bump_generation()` | Any thread. The counter is atomic |

A worker thread manages backend state over its lifecycle. It attaches backend state with `wui_tk_font_thread_attach()` at worker start and job start, flushes deferred buffers with `wui_tk_glyph_cache_flush_deferred()` at job start, and frees resources with `wui_tk_glyph_cache_thread_detach()` and `wui_tk_font_thread_detach()` before exit. Backend functions also attach thread state on demand.

### Counters

| Counter | Scope | Changes when |
|---|---|---|
| `wui_tk_font_generation()` | Per session, atomic | A family update, a hinting or antialiasing change, `wui_tk_font_backend_shutdown()`, or Core Text font registration in that session increments it, and so does `wui_tk_font_bump_generation()` |
| `wui_tk_font_instance_cache_key()` | Per instance, computed | Mixes `session->id`, instance `id`, and `(uint32_t)generation` so keys from different sessions never collide in shared caches |
| `built_gen` | Per instance | A rebuild or a new instance writes the session's current font generation to `built_gen` |
| `built_fg`, `built_bg` | Per instance | A rebuild writes the session's current tile colors to `built_fg` and `built_bg` |
| `run_stamp` | Per instance | Each run cache insertion increments it, and a cache hit updates the entry stamp. Eviction drops the entry with the oldest stamp |
| `ft->sync_epoch` | FreeType, per session, atomic | A family reload, a hinting change, or backend shutdown for that session increments it |
| `applied_px` | FreeType, per face slot | `wui_tk_ft_size_faces()` updates the requested pixel size on each slot when the thread switches sizes. The raster cache distinguishes sizes in its key |
| `ts->synced_epoch` | FreeType, per thread TLS slot | Records the session `sync_epoch` at which this TLS slot loaded its faces. When it differs from `ft->sync_epoch`, the next backend call reloads the slot's faces |
| `ts->fit_pass` | FreeType, per thread TLS slot | Each run fit pass increments it, and raster cache entries of the current pass stay protected from eviction during that pass. Core Text uses `ct_use_pass` for the same protection |
| `slot_reuse` | FreeType, per face slot | Releasing a face slot increments it, which invalidates older raster cache entries in that slot |
| `ts->face_stamp` | FreeType, per thread TLS slot | Face loads and shaped runs increment it, and face eviction drops the slot with the oldest stamp |
