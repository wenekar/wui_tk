# Font API

wui_tk text has two font stacks. The role-based font system renders proportional and monospace scene text (`WUI_TK_OP_TEXT_RUN`). The cell-font stack renders monospace grid text for the cell grid and the pixel-space scene painter. Applications reach both stacks through the public font API, and every other font declaration is internal to wui_tk.

## Public Font API

The public font API is the eleven functions in `include/wui_tk/font.h` plus the cell-style flags, cell-metrics query, and grapheme interning functions in `include/wui_tk/cell_font.h` (re-exported by `include/wui_tk/grid.h`).

### Application font API

Applications configure fonts through eleven functions in `include/wui_tk/font.h`. The names follow FreeType's conventions: a verb before its noun, `new` and `done` for an allocation and its release, `attach` for a registration without a handle, and a `memory` variant that borrows its buffer. Every function returns `wui_tk_status` except `wui_tk_font_done_family_list()`, `wui_tk_font_begin_frame()`, and `wui_tk_font_done()`, and output parameters come last with an `a` prefix.

| Function | Effect |
|---|---|
| `wui_tk_font_set_settings()` | Applies the cell family list, cell point size, hinting, antialiasing, and smoothing |
| `wui_tk_font_get_settings()` | Writes the current settings; `cell_family` is borrowed until the next `wui_tk_font_set_settings()` or `wui_tk_font_done()` call |
| `wui_tk_font_get_raster_modes()` | Writes the static raster mode tables of the active backend |
| `wui_tk_font_new_family_list()` | Allocates a sorted snapshot of the installed families, including families of attached files and directories |
| `wui_tk_font_done_family_list()` | Releases a family list |
| `wui_tk_font_attach_file()` | Registers a font file for scene text and, where the platform allows, for family resolution |
| `wui_tk_font_attach_memory()` | Registers an in-memory font for scene text |
| `wui_tk_font_attach_dir()` | Registers the supported font files of a directory for cell-font family resolution |
| `wui_tk_font_get_epoch()` | Writes a counter that increases whenever text measurement can change |
| `wui_tk_font_begin_frame()` | Creates the shared role-based font system on demand, applies positive display scale, and polls background system-font scan completion |
| `wui_tk_font_done()` | Ends the font session after windows and renderers are destroyed |

The header also defines the cell point-size bounds that settings use.

| Macro | Value | Meaning |
|---|---|---|
| `WUI_TK_FONT_DEFAULT_SIZE_PT` | 10 | Cell point size that `cell_size_pt` at or below 0 selects |
| `WUI_TK_FONT_MIN_SIZE_PT` | 6 | Smallest cell point size that text renders at |
| `WUI_TK_FONT_MAX_SIZE_PT` | 1000 | Largest cell point size that text renders at |

`wui_tk_font_set_settings()` copies the `cell_family` string, so the caller can overwrite or free its settings as soon as the call returns. It compares each field against the current settings and applies only the fields that differ. A family change reloads the cell-font family set and increments the font generation; a size change also increments the font generation, because instances and cached layout that use the default size measure differently afterward. A hinting or antialiasing change reaches both the cell-font stack and the shared font system. The update stages the owned family copy before it changes any configuration, so a failed allocation leaves the previous settings and epoch in place.

`wui_tk_font_get_raster_modes()` returns pointers to compile-time static `wui_tk_enum_name` tables that the active backend filters at build time: the FreeType and DirectWrite backends offer every hinting style and antialiasing mode, and Core Text offers `auto`, `none`, and `off` for hinting and `auto`, `grayscale`, and `mono` for antialiasing. The first entry of each enum value is its canonical name and later entries with the same value are accepted aliases, so the tables work with `WUI_TK_OPT_TYPE_ENUM`, which reports the first entry per value as the UI choice. No name repeats within a table, even with different letter case. The pointers stay valid for the process lifetime and need no release.

`wui_tk_font_attach_dir()` copies the path, resolves it at attachment time, and registers the directory's supported font files for cell-font family resolution before it returns. Accepted families are visible to `wui_tk_font_new_family_list()` when the call returns, and a configured family that only the directory provides resolves on the next family reload without another settings change. The call initializes the cell-font family resolver on demand and never creates the shared font system. A repeated attachment of the same path changes nothing. The call returns `WUI_TK_ERR_IO` when the directory cannot be read or the backend rejects registration and `WUI_TK_ERR_UNSUPPORTED` where directory registration is unavailable; files registered before an error remain registered until teardown.

`wui_tk_font_done()` releases both font stacks, invalidates grapheme IDs, and unregisters the application fonts that wui_tk registered for the session: fontconfig application registrations drop with the released fontconfig reference (and `src/font/fc_dl.c` calls `FcFini()` and `dlclose()` when the reference count reaches zero), and Core Text unregisters the URLs the session registered. Configured settings carry into the next session, and the epoch counter never decreases across teardown. The caller can release borrowed memory-font buffers when the call returns. Applications that never create a cell-font instance still call `wui_tk_font_done()` once their attached fonts leave the process.

### Shared font system

wui_tk owns a single role-based font system for the process, the shared font system, which renders scene text. `wui_tk_font_attach_file()`, `wui_tk_font_attach_memory()`, and `wui_tk_font_begin_frame()` (called by `wui_tk_app_run()`) create the shared font system on first use, with system fallback enabled for the regular (weight 400), bold (700), and monospace (400) roles. Creation does not start a background system-font scan automatically; fallback glyphs resolve lazily on the calling thread on first miss, avoiding platform font-resolver startup and extra thread memory when attached fonts cover all rendered glyphs. Callers that want asynchronous warmup can start a scan explicitly with `wui_tk_font_start_system_scan()`: when that scan finishes, the scan worker calls the wake function that the host registered (the SDL3 host registers `wui_tk_host_sdl3_wake_main_loop()`), and the next `wui_tk_font_begin_frame()` call discards cached fallback placeholders and applies the current device pixel ratio.

Renderers, hosts, and audits use the shared font system only when it exists and never create it. Without it they measure and draw text with the 5x7 bitmap font, so an application that renders only cell-font text, such as one built on the yasl host, never pays for the role-based font system.

| Component | Steady-state behavior |
|---|---|
| Memory-mapped font files | `wui_tk_font_attach_file()` and system fallback lookups map regular font files read-only via `mmap()` on POSIX or `MapViewOfFile()` on Windows, falling back to a bounded heap read for non-regular files or failed mappings; mapped blobs deduplicate by file identity and share reference-counted backend face handles across roles |
| Glyph atlas | `wui_tk_atlas_init()` allocates a `512x512` R8 coverage atlas (growing up to `4096x4096`) and defers allocating the RGBA8 plane until a color or subpixel glyph requires it; atlas growth rescales cached glyph UVs in place and increments the shared system epoch, and per-plane dirty rectangles drive sub-region GPU uploads |
| Dynamic Fontconfig (`src/font/fc_dl.c`) | On FreeType builds, `wui_tk_fc_acquire_config()` loads `libfontconfig.so.1` (`libfontconfig.1.dylib` on macOS) via `dlopen()` and reuses the `FcInit()` configuration via `FcConfigReference(NULL)` instead of parsing configuration XML twice; OS raster preference probes release their temporary configuration immediately, and `wui_tk_fc_release_ref()` calls `FcFini()` and `dlclose()` (plus `malloc_trim(0)` on glibc) when the reference count returns to zero |
| Word-shaping cache | A lazily allocated `20.4 KiB` (20,848-byte) two-way set-associative cache gated by a two-hit admission filter and invalidated on `shape_epoch` changes caches shaped short words so repeated UI labels bypass HarfBuzz shaping |

`wui_tk_font_attach_file()` and `wui_tk_font_attach_memory()` add faces to the shared font system. A face attached without `WUI_TK_FONT_ATTACH_MERGE` becomes the primary face of its role and replaces every face attached to that role before it; a merged face extends the role's chain. A code point in a face's `exclude_ranges` falls through to the next face of the chain, which is how an icon font merged after a text face serves the icon code points. Attached faces remain registered until `wui_tk_font_done()`. A memory font is borrowed, so its bytes must remain valid until that call.

An attached file also becomes resolvable by family name in the cell-font stack where the platform resolver supports single-file registration. The FreeType backend calls `FcConfigAppFontAddFile()` and, whenever it pins fontconfig again, adds every attached file that fontconfig's application font set does not already contain: fontconfig discards application fonts when its last reference is released and `src/font/fc_dl.c` unloads `libfontconfig.so.1` via `FcFini()` and `dlclose()`, but retains them while another caller, such as a fallback lookup or explicit system scan on the shared font system, retains a reference. The FreeType backend registers a directory with `FcConfigAppFontAddDir()` under the fontconfig query lock and retains the resolved directory path for the same replay. The Core Text backend registers files and directory font URLs at process scope and unregisters the URLs that the session added when `wui_tk_font_done()` runs. The DirectWrite backend does not register files or directories. Cell-font text cannot use memory fonts, because fontconfig and Core Text resolve families from files.

`wui_tk_font_get_epoch()` sums the font generation, the shared system epoch (faces, display scale, and raster settings), and the shared system fallback epoch (system fallback faces that become available). The sum increases whenever any part does. When shutdown destroys the shared system, its last epoch carries into the sum, so the counter never decreases.

### Cell-grid font API

The cell grid and the pixel-space scene painter describe text with `wui_tk_grid_font`, a plain descriptor of two numbers in `include/wui_tk/types.h`, instead of a font instance handle.

| Field | Meaning |
|---|---|
| `size_pt` | Point size. At or below 0 selects the current configured default, and the resolved size clamps to the supported point-size range |
| `scale_120` | Display scale in 1/120 units. 0 selects 120 (1.0x) |

wui_tk resolves a descriptor to a retained cell-font instance in one internal resolver that cell-metrics queries, grid painting, and scene painting share. The resolver initializes the cell-font backend on demand, normalizes the descriptor before each lookup, refreshes a stale instance, and keys a small LRU of retained instances by the normalized point size and scale. Eviction releases the retained reference, and teardown releases every retained reference before the instance list frees, so a caller holds the descriptor for as long as it draws and never manages instance lifetimes.

`wui_tk_grid_get_cell_metrics()` writes the cell dimensions, baseline, and raster pixel size of the resolved font, and `wui_tk_grid_intern_grapheme()` interns a multi-codepoint grapheme into a 32-bit cell text value. Both live in `include/wui_tk/cell_font.h` (included by `include/wui_tk/grid.h`) regardless of `WUI_TK_ENABLE_CELL_GRID`.

| Function | Contract |
|---|---|
| `wui_tk_grid_get_cell_metrics(font, ametrics)` | Writes the resolved metrics. `WUI_TK_ERR_INVALID_ARG` for a NULL `ametrics`, `WUI_TK_ERR_OUT_OF_MEMORY` on allocation failure, `WUI_TK_ERR_UNSUPPORTED` when metrics are unavailable. Call on the main thread between frames |
| `wui_tk_grid_intern_grapheme(cps, len)` | Returns a 32-bit cell text value valid until `wui_tk_font_done()` or a grapheme table reset. Returns 0 when `cps` is NULL or `len <= 0`, returns `cps[0]` when `len == 1` or allocation fails, and returns identical handles for identical multi-codepoint sequences within a grapheme epoch. Runs concurrently, including inside `read_row` |

Interning keeps existing IDs stable when the table fills: a lookup runs before the capacity check, and only a new sequence triggers the single reset that retires every previous ID. A grapheme handle keeps the intern epoch in its cell-cache glyph ID, so tiles of a retired handle cannot serve a recycled one.

`wui_tk_grid_cell.style` carries `WUI_TK_CELL_STYLE_*` flags: bold and italic select the face variant, emoji and text request a presentation, and wide rasterizes the glyph two cells wide.

#### Row adapters

The renderer never calls into the terminal: the adapter fills resolved cells and the renderer owns row walking, shaping, and glyph fetching.

| Callback | Contract |
|---|---|
| `read_row(source, row, c0, c1, out_cells)` | Fills `out_cells[i]` with the resolved cell of column `c0 + i`. Required. Independent calls run concurrently, including for the same row |
| `line_size(source, row)` | Row scaling mode. NULL selects `WUI_TK_LINE_SINGLE` |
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
| `src/font/internal/font_system.h` | Role-based font system: face handles, source descriptors, metrics, shaping, measurement, and grid glyph fetches |
| `src/font/internal/cell_font.h` | Cell-font stack internals: instance acquisition, raster planes, backend and thread control, and family and size configuration |
| `src/font/internal/style.h` | Compile-time assertion aligning `wui_tk_grid_style_flag` with `wui_tk_font_style_flag` |
| `src/font/internal/cell_resolver.h` | Internal teardown and test hooks for the descriptor-to-instance resolver |
| `src/font/internal/shared.h` | Creation, wake registration, and destruction for the shared font system |
| `src/font/internal/glyph.h` | Glyph, tile, and run cache structures of an instance |
| `src/font/internal/backend.h` | Platform backend interface for cell-font rendering and run shaping |
| `src/font/internal/fc_dl.h` | Reference-counted dynamic Fontconfig loader (`dlopen()` / `dlclose()`) shared by FreeType font modules |
| `src/font/internal/freetype.h` | FreeType cell-font backend internals: face slots (`wui_tk_ft_face_slot`), thread-local FreeType library and ASCII glyph-ID cache, Fontconfig queries, fallback scanning, and HarfBuzz run shaping |
| `src/font/internal/layout.h` | OpenType GSUB/GPOS layout reach analysis (`wui_tk_font_layout`) for fast shaping bypass in cell runs |
| `src/font/internal/shaping.h` | Shared HarfBuzz shaping helper (`wui_tk_cell_shape_text()`) suppressing ligatures across long `=` runs |

### Style and variant bits

A style is a `uint16_t` bitmask of `wui_tk_font_style_flag` values: bold, italic, emoji, text, and wide. A variant is the index of one of the four faces of a family, `wui_tk_font_variant`: regular (0), bold (1), italic (2), and bold italic (3). `wui_tk_font_variant_of()` computes the variant as `style & WUI_TK_FONT_STYLE_VARIANT_MASK`, so the bold and italic style bits double as the variant index.

Four bit sets share this layout: the public `WUI_TK_CELL_STYLE_*` flags of `include/wui_tk/cell_font.h`, the public `WUI_TK_GRID_TEXT_*` flags of `include/wui_tk/scene.h` (bold and italic only), the role-based font system's `WUI_TK_GRID_*` grid shaping flags, and the internal `WUI_TK_FONT_STYLE_*` flags. `src/font/spi/cell.h` and `src/font/internal/style.h` hold one `WUI_TK_STATIC_ASSERT` per pair, so a drifted bit fails the build. Renderers convert scene grid text flags with `wui_tk_font_style_of_grid_text()` instead of mapping bits by hand.

### Vocabulary

| Word | Meaning |
|---|---|
| lookup | A cache read that returns a found entry or NULL and never builds data. Only internal code uses `wui_tk_cache_slot_lookup()`. OpenType layout analysis in `src/font/internal/layout.h` uses the term for a different concept |
| fetch | A cache read that builds missing data and returns a borrowed pointer. `wui_tk_glyph_cache_fetch()` and `wui_tk_glyph_cache_fetch_tile()` perform fetches |
| acquire | An operation that returns an owned reference. `wui_tk_font_instance_unref()` releases one reference, and `wui_tk_font_instance_ref()` adds one |
| render | An operation that rasterizes glyphs without reading or writing the cache. `wui_tk_font_instance_render_glyph()` writes pixels into a caller-provided `wui_tk_glyph` |
| rebuild | The operation in `wui_tk_glyph_cache_rebuild()`. It reopens the face when the font generation changes, drops every cached glyph, tile, and run of the instance, and caches the ASCII and Latin-1 glyphs again |
| thread attach, thread detach | Management of per-thread backend state. `wui_tk_font_thread_attach()` initializes thread state before use, `wui_tk_font_thread_detach()` frees it, and `wui_tk_glyph_cache_thread_detach()` frees per-thread glyph cache buffers |
| cell-font handle | An opaque face handle for one font size, `wui_tk_cell_font_handle`. The backend in `src/font/internal/backend.h` creates and owns it. Each instance stores one handle in `face`, and the handle can be NULL |
| descriptor | A `wui_tk_font_instance_desc`, which holds the family list, size, display scale, weight, slant, and the monospace or proportional choice. `wui_tk_font_instance_acquire()` takes one |
| slot | A storage location, with three meanings. A cache slot (`wui_tk_cache_slot`) stores one glyph or tile and publishes the buffer through an atomic pointer, with the key in the buffer header. A face slot (`wui_tk_ft_face_slot`, FreeType) holds one font file and its four variants. Variant arrays use `wui_tk_font_variant` as an index, not a slot index |
| variant | One of the four faces of a family; see [Style and variant bits](#style-and-variant-bits). Variant arrays include `wui_tk_ft_face_slot.styles[]` and `hb[]`, `wui_tk_font_instance.layouts[]`, and the Core Text `hb_face[]` and `hb_font[]` |
| style | A bitmask of `wui_tk_font_style_flag` values; see [Style and variant bits](#style-and-variant-bits). A style does not carry raw cell attributes |
| `_px` | A length in device pixels |
| `_pt` | A size in points. `WUI_TK_FONT_PT_TO_PX()` converts points to device pixels at scale 1 |
| `_120` | A display scale in 1/120 units. 120 represents scale 1, and 0 represents 120 |
| `built_*` | A snapshot value that the instance stores at its last rebuild. `built_gen` stores the font generation, and `built_fg` and `built_bg` store the tile colors. Stale checks compare these snapshots against current values |

### Ownership and lifetime

| Call | Result | Lifetime |
|---|---|---|
| `wui_tk_font_instance_acquire()` | Owned reference, or NULL | Valid until `wui_tk_font_instance_unref()` releases it |
| `wui_tk_font_instance_ref()` | The same pointer, one more reference | Valid until a matching `wui_tk_font_instance_unref()` call |
| `wui_tk_font_instance_unref()` | Nothing | Releases one reference. The final unref frees the instance, its caches, and its face |
| `wui_tk_font_instance_default()` | Borrowed, can be NULL | Valid between `wui_tk_cell_font_init()` and `wui_tk_cell_font_shutdown()`, which `wui_tk_font_done()` calls. NULL before initialization or after initialization fails |
| `wui_tk_font_instance_metrics()` | Borrowed | Valid for the lifetime of the instance. A rebuild updates the values in place |
| `wui_tk_glyph_cache_fetch()` | Borrowed glyph | See [Glyph and tile pointers](#glyph-and-tile-pointers) |
| `wui_tk_glyph_cache_fetch_tile()` | Borrowed pixels, or NULL | See [Glyph and tile pointers](#glyph-and-tile-pointers) |
| `wui_tk_glyph_cache_shape_segment()` | A `wui_tk_glyph_span` passed to `emit` | Valid only during that `emit` callback |
| `wui_tk_font_instance_render_glyph()` | Fills a caller-owned `wui_tk_glyph` | Allocated planes remain valid until `wui_tk_glyph_release()` frees them. Later renders into the same glyph reuse the planes |
| `wui_tk_font_list_families()` | Owned array of owned strings | The caller frees the array and each string. `wui_tk_font_new_family_list()` wraps this call for applications |

`wui_tk_font_instance_acquire()` interns font instances. An identical descriptor reuses the existing instance while a reference exists. A cache hit rebuilds a stale instance in place and invalidates the previous glyph pointers of that instance.

`wui_tk_font_instance_default()` also rebuilds a stale instance in place. A rebuild invalidates the existing glyph pointers of the default instance.

#### Glyph and tile pointers

A fetch result comes from one of four sources:

- Thread scratch: Allocation failures return scratch storage. For `wui_tk_glyph_cache_fetch()`, code points above U+10FFFF also return scratch storage, and for those code points `wui_tk_glyph_cache_fetch_tile()` returns NULL. Scratch memory stays valid until the next `wui_tk_glyph_cache_fetch()` or `wui_tk_glyph_cache_fetch_tile()` call on the same thread. Because `wui_tk_glyph_cache_fetch_tile()` calls `wui_tk_glyph_cache_fetch()`, a tile fetch also overwrites scratch memory.
- A cache slot in serial mode: Refilling a slot with a new key overwrites the existing glyph in place, so existing pointers then reference the new glyph.
- A cache slot in parallel mode: Refilling a slot allocates a new buffer, and published buffers never change. Concurrent refills by several threads produce separate buffers. The replacing thread puts the replaced buffer on its deferred free list, and replaced buffers remain valid until `wui_tk_glyph_cache_flush_deferred()` or `wui_tk_glyph_cache_flush_frame()` runs on that thread.
- A primed ASCII tile: An instance rebuild frees primed tiles immediately without putting them on a deferred list.

Every rebuild retires all glyphs, tiles, and runs of an instance, and in serial mode it frees that memory immediately. Five functions trigger a rebuild: `wui_tk_glyph_cache_rebuild()`, `wui_tk_glyph_cache_begin_frame()`, `wui_tk_glyph_cache_refresh()`, `wui_tk_font_instance_acquire()`, and `wui_tk_font_instance_default()`. Fetch and shape operations never trigger a rebuild. A rebuild invalidates every previously returned fetch pointer.

`wui_tk_glyph_span` cells come from run cache entries or thread scratch (`priv_run_cells`). In parallel mode, cache eviction can retire a run entry, and evicted entries remain valid until `wui_tk_glyph_cache_flush_frame()` runs. Span cells therefore stay valid through the end of the `emit` callback.

### Glyphs and cell fit

`wui_tk_glyph` holds one raster. Pixel (0, 0) sits at (`x_offset`, `y_offset`) from the pen origin, which is the left edge of the baseline. `advance` is the pen step after the glyph. `width` and `height` are the raster size, and they vary with the glyph.

A cell glyph covers its cell, so both offsets are relative to the corner of the cell. `y_offset` is the row that holds the first raster row. A narrow glyph stays where the pen puts it, and the ink is not moved to the middle of its columns. The cell path keeps its centering so that cell output does not change.

`wui_tk_font_instance_render_glyph_at()` renders a glyph at `phase` quarter pixels. The glyph cache keys the phase with the code point and the style, so a phase-zero glyph and a placed glyph do not share an entry. The FreeType backend moves the outline in the 26.6 grid, and the Core Text backend moves the drawing context.

A tile is a glyph pre-blended over the current default colors. Only a glyph without color, without an x offset, and exactly one cell wide qualifies, so `wui_tk_glyph_cache_fetch_tile()` returns NULL for any other glyph, including a subpixel-antialiased glyph that extends past its cell.

### Font descriptors

`wui_tk_font_instance_desc` in `src/font/internal/cell_font.h` holds the request for an instance. A zero field takes its configured default, so an all-zero descriptor gives the default instance.

| Field | Meaning | Default |
|---|---|---|
| `family_list` | Reserved for per-instance family selection. `wui_tk_font_instance_acquire()` ignores the value; pass NULL | NULL. The instance uses the configured family list |
| `size.pt` | Point size | `wui_tk_font_configured_size()` |
| `size.scale_120` | Display scale in 1/120 units | 120 |
| `weight` | CSS weight from 100 to 900 | `WUI_TK_FONT_WEIGHT_REGULAR` |
| `slant` | Base slant, one value of `wui_tk_font_slant` | `WUI_TK_FONT_SLANT_NORMAL` |
| `proportional` | Requests the natural advance of each glyph | false, one advance for every glyph |

A weight of `WUI_TK_FONT_WEIGHT_BOLD_MIN` or more adds `WUI_TK_FONT_STYLE_BOLD` to every glyph request of the instance, and a slant other than `WUI_TK_FONT_SLANT_NORMAL` adds `WUI_TK_FONT_STYLE_ITALIC`. The instance adds these bits to the style that the caller passes to `wui_tk_glyph_cache_fetch()`, `wui_tk_glyph_cache_shape_segment()`, and `wui_tk_font_instance_render_glyph()`. The glyph cache key holds the result, so every instance caches its own glyphs. The backend draws the face when the family has one and synthesizes it when the family does not.

`wui_tk_font_instance_monospace()` reports the advance choice, and `wui_tk_font_instance_weight()` reports the weight.

#### One family set for the process

Every cell-font instance renders with one family set for the process, which the configured family list selects. `wui_tk_font_set_settings()` changes the configured family list by installing a staged copy with `wui_tk_font_set_family_owned()`, and internal font callers and tests can call `wui_tk_font_set_family()` directly. The change increments the font generation, so every instance rebuilds at the next frame start. `wui_tk_font_instance_acquire()` never changes the configured family list, regardless of the descriptor `family_list`. An application that previews another family switches the configured family list with `wui_tk_font_set_settings()` and restores it afterward.

FreeType selects the family set process-wide, and each attached thread refreshes its face table when it observes the new FreeType face epoch. Core Text stores a `CTFontRef` for each variant in its own handle.

**Status (as of 2026-11-30):** Instances do not store a family, so the descriptor `family_list` is reserved. Per-instance families require a family-keyed face table in the FreeType backend; the Core Text backend already builds its `CTFontRef`s for each handle it opens.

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

Tile colors are process-global, and each frame defines one color pair. Only `wui_tk_glyph_cache_begin_frame()` updates tiles to match the current colors, and a `wui_tk_glyph_span.tiles` pointer performs no color check.

Each frame refreshes its fonts on the frame thread before any glyph fetch. The descriptor resolver in `src/font/cell_resolver.c` calls `wui_tk_glyph_cache_refresh()` on every hit, so grid and scene painting that resolve a `wui_tk_grid_font` always see a current instance. The grid cursor band in `src/render/grid/draw.c` refreshes its instance the same way. Neither path calls `wui_tk_glyph_cache_begin_frame()`, so default-color tiles keep their colors.

`wui_tk_font_instance_cache_key()` returns an opaque key that changes whenever instance identity or the font generation changes. A key mismatch against a painted buffer means that the buffer requires a full repaint. The key is not a monotonic version number.

### Failed reopen

`wui_tk_glyph_cache_rebuild()` reopens the face of a stale instance through these steps:

1. It frees the layout analysis data of each variant.
2. It closes the previous face and sets the face pointer to NULL.
3. It opens a new face for the configured family at the instance size.
4. When the open succeeds, it measures the new face. A measurement failure preserves the previous metrics.
5. When the open fails, the face pointer remains NULL, and `wui_tk_cell_font_measure_desc()` opens, measures, and closes a temporary face. When that measurement also fails, the previous metrics remain.
6. It records the current font generation in `built_gen`, even after a failure.

An open failure permanently drops the previous face. An instance without a face renders cell-aligned symbols directly, renders ASCII characters with an internal 5x7 font, replaces other code points with replacement glyph boxes, and performs no text shaping.

A reopen failure does not trigger retries on later frames, because `built_gen` matches the current generation. The next generation increment triggers a new reopen attempt at the start of the next frame. The function returns no error status.

`wui_tk_font_instance_acquire()` creates new instances with stricter error handling. It returns NULL when the face fails to open and the temporary measurement fails, and it also returns NULL when measuring an opened face fails.

### Re-entrancy

`wui_tk_glyph_cache_shape_segment()` stores scratch data in thread-local buffers: `seg_canon`, `seg_roles`, and `priv_run_cells`. A recursive call of `wui_tk_glyph_cache_shape_segment()` from inside its `emit` callback overwrites or frees active thread scratch buffers.

Segment scratch memory grows to fit the longest shaped segment on that thread. `wui_tk_glyph_cache_reserve_segment(n)` preallocates scratch capacity for `n` code points, which avoids reallocations during later shaping of up to `n` code points.

The `emit` callback can safely call `wui_tk_glyph_cache_fetch()` and `wui_tk_glyph_cache_fetch_tile()`. These fetches do not modify the run cache, `priv_run_cells`, or segment scratch memory, so previously returned span cells remain valid. Glyph renders within nested fetches allocate separate planes.

A font generation increment during `emit` frees no memory. Nested fetches do not rebuild instances, which preserves span cells and layout analysis data. Thread callbacks such as Core Text font registration can increment the generation at any time, and the next frame start completes the instance rebuild.

The rebuilding functions (`wui_tk_glyph_cache_rebuild()`, `wui_tk_glyph_cache_begin_frame()`, `wui_tk_glyph_cache_refresh()`, `wui_tk_font_instance_acquire()`, and `wui_tk_font_instance_default()`) invalidate cache data and must not run inside an `emit` callback.

### Thread affinity

| Call | Thread |
|---|---|
| `wui_tk_cell_font_init()`, `wui_tk_cell_font_shutdown()` | Main thread only |
| `wui_tk_font_instance_acquire()`, `wui_tk_font_instance_ref()`, `wui_tk_font_instance_unref()` | Main thread only. Reference counts and instance lists have no locking |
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
| `wui_tk_font_generation()` | Global, atomic | A family update, a hinting or antialiasing change, `wui_tk_font_backend_shutdown()`, or Core Text font registration increments it, and so does `wui_tk_font_bump_generation()` |
| `wui_tk_font_instance_cache_key()` | Per instance, computed | Equals `(id << 32) \| (uint32_t)generation` |
| `built_gen` | Per instance | A rebuild or a new instance writes the current font generation here |
| `built_fg`, `built_bg` | Per instance | A rebuild writes the current tile colors here |
| `run_stamp` | Per instance | Each run cache insertion increments it, and a cache hit updates the entry stamp. Eviction drops the entry with the oldest stamp |
| `wui_tk_ft_sync_epoch` | FreeType, global, atomic | A family reload, a hinting change, or backend shutdown increments it |
| `applied_px` | FreeType, per face slot | `wui_tk_ft_size_faces()` updates the requested pixel size on each slot when the thread switches sizes. The raster cache distinguishes sizes in its key |
| `synced_epoch` | FreeType, per thread | Records the epoch at which this thread loaded its faces. When it differs from `wui_tk_ft_sync_epoch`, the next backend call reloads the thread's faces |
| `fit_pass` | FreeType, per thread | Each run fit pass increments it, and raster cache entries of the current pass stay protected from eviction during that pass. Core Text uses `ct_use_pass` for the same protection |
| `slot_reuse` | FreeType, per face slot | Releasing a face slot increments it, which invalidates older raster cache entries in that slot |
| `wui_tk_ft_face_stamp` | FreeType, per thread | Face loads and shaped runs increment it, and face eviction drops the slot with the oldest stamp |
