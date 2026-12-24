// xploit_game_ui — public C ABI.
//
// All strings are UTF-8. Unless stated otherwise every function must be called
// from the host application's main thread (the Unity main thread). Functions
// marked [submission thread] are invoked by the graphics backend.
//
// View handles are 64-bit ids composed of {slot index, generation}. A stale id
// (destroyed view) is rejected by every function; it never dereferences freed
// memory.
//
// A struct that starts with struct_size may get more fields at its end. Set it to
// sizeof the struct in the header you compile with: a newer library takes the
// smaller one of an older header.
//
// No function throws. What fails inside, for want of memory say, is logged as an
// error, and the function returns XGU_ERR_INTERNAL, or false, 0 or NULL.

#ifndef XPLOIT_GAME_UI_XGU_H
#define XPLOIT_GAME_UI_XGU_H

#include <stdbool.h>
#include <stdint.h>

#if defined(XGU_STATIC)
#define XGU_API
#elif defined(_WIN32)
#if defined(XGU_BUILDING_DLL)
#define XGU_API __declspec(dllexport)
#else
#define XGU_API __declspec(dllimport)
#endif
#else
#define XGU_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t xgu_view_id;
#define XGU_INVALID_VIEW ((xgu_view_id)0)

typedef enum xgu_status {
    XGU_OK = 0,
    XGU_ERR_INVALID_ARGUMENT = 1,
    XGU_ERR_INVALID_VIEW = 2,
    XGU_ERR_NOT_INITIALIZED = 3,
    XGU_ERR_UNSUPPORTED = 4,
    XGU_ERR_INTERNAL = 5
} xgu_status;

typedef enum xgu_log_level {
    XGU_LOG_DEBUG = 0,
    XGU_LOG_INFO = 1,
    XGU_LOG_WARNING = 2,
    XGU_LOG_ERROR = 3
} xgu_log_level;

typedef void (*xgu_log_fn)(void* user, int level, const char* message);

typedef enum xgu_texture_format {
    XGU_FORMAT_BGRA8 = 0, /* D3D12 provider default; matches TextureFormat.BGRA32 */
    XGU_FORMAT_RGBA8 = 1  /* CPU provider default; matches TextureFormat.RGBA32 */
} xgu_texture_format;

typedef enum xgu_provider {
    XGU_PROVIDER_AUTO = 0,           /* D3D12 external if Unity runs D3D12, otherwise CPU */
    XGU_PROVIDER_D3D12_EXTERNAL = 1, /* zero-copy: plugin-owned ID3D12Resource, CreateExternalTexture */
    XGU_PROVIDER_D3D12_COPY = 2,     /* one GPU copy into a typeless texture, which can be read as sRGB */
    XGU_PROVIDER_CPU = 3,            /* Skia raster + LoadRawTextureData */
    XGU_PROVIDER_NONE = 4            /* no graphics device available */
} xgu_provider;

/* Offsets from xgu_render_event_base() for GL.IssuePluginEvent / CommandBuffer.IssuePluginEventAndData. */
typedef enum xgu_render_event {
    XGU_EVT_PAINT = 0,
    XGU_EVT_TEXTURE = 1, /* data: a texture id. The commands before it drew new contents into the texture */
    XGU_EVT_GC = 2,
    XGU_EVT_WARM_UP = 3, /* one step of what xgu_warm_up_remaining() counts */
    XGU_EVT_COUNT = 4
} xgu_render_event;

/* Bit flags returned by xgu_view_status(). */
enum xgu_view_status_flags {
    XGU_ST_TEXTURE_READY = 1 << 0,     /* native texture holds at least one painted frame */
    XGU_ST_TEXTURE_RECREATED = 1 << 1, /* native texture pointer changed (resize); cleared on read */
    XGU_ST_DEVICE_LOST = 1 << 2,       /* graphics device lost; recreate the view */
    XGU_ST_PIXELS_READY = 1 << 3       /* CPU provider: a new pixel buffer is available */
};

typedef enum xgu_init_flags {
    XGU_INIT_SINGLE_THREADED = 1 << 0, /* run the runtime inline on the calling thread (tests, tools) */
    /* V8 interprets scripts and never makes machine code of them, for pages the game
       did not write itself (see SECURITY.md). V8 is set up once in a process: with
       another value later, xgu_initialize goes on with the first and logs it. */
    XGU_INIT_NO_JIT = 1 << 1
} xgu_init_flags;

typedef struct xgu_init_desc {
    uint32_t struct_size; /* sizeof(xgu_init_desc) */
    xgu_log_fn log_fn;    /* optional; may be NULL */
    void* log_user;
    const char* data_dir; /* optional; directory searched first for icudtl.dat */
    uint32_t flags;       /* xgu_init_flags */
} xgu_init_desc;

/* Lifecycle state of a view (see docs/threading.md). A page whose view has no
   JavaScript (xgu_view_js_available) is drawn but stays at XGU_STATE_DOM_READY.
   A load that failed leaves the state alone: see xgu_view_load_status. */
typedef enum xgu_view_state {
    XGU_STATE_CREATED = 0,
    XGU_STATE_LOADING = 1,
    XGU_STATE_DOM_READY = 2,
    XGU_STATE_JS_READY = 3,
    XGU_STATE_INTERACTIVE = 4,
    XGU_STATE_PAUSED = 5,
    XGU_STATE_DESTROYED = 6
} xgu_view_state;

typedef struct xgu_view_desc {
    uint32_t struct_size; /* sizeof(xgu_view_desc) */
    uint32_t width;       /* device pixels */
    uint32_t height;      /* device pixels */
    float device_pixel_ratio;
    xgu_texture_format format;
    xgu_provider provider;
    const char* ui_root; /* absolute directory that confines asset access; NULL: the view reads no files */
    const char* name;    /* optional debug name */
} xgu_view_desc;

typedef void (*xgu_render_event_fn)(int event_id, void* data);

/* -------------------------------------------------------------------------- */
/* Process                                                                     */
/* -------------------------------------------------------------------------- */

XGU_API const char* xgu_version(void);

/* Always returns 42: shows that the library is loaded and can be called. */
XGU_API int xgu_ping(void);

/* Writes a message through the active log sink (IUnityLog in Unity). Any thread. */
XGU_API void xgu_log_test(const char* message);

XGU_API xgu_status xgu_initialize(const xgu_init_desc* desc);
XGU_API void xgu_shutdown(void);
XGU_API bool xgu_is_initialized(void);

/* Any thread. Replaces the log callback given in xgu_initialize. */
XGU_API void xgu_set_log_callback(xgu_log_fn fn, void* user);

/* Advances every view by one frame on the runtime thread: JavaScript timers and
   animation frames, CSS animations, layout and painting. Call once per host
   frame with a monotonic time in seconds. The first tick after a load or a pause
   only sets the time to count from.

   Between two ticks a view paints at once for the first message or input that
   changes it. The ones after that show with the next tick, or 50 ms later when
   none comes. */
XGU_API void xgu_tick(double time_seconds);

/* Log queueing. With the queue enabled, log messages (including console.* from
   JavaScript, which runs on the runtime thread) are buffered instead of being
   passed to the log callback, so the host can report them on its main thread.
   Disabling flushes whatever is still queued through the callback. */
XGU_API void xgu_log_queue_enable(bool enabled);

/* Pops the oldest queued message. Returns false when the queue is empty.
   `out_message` stays valid until the next xgu_log_poll call on this thread.
   `out_view` (may be NULL) names the view the message came from, or
   XGU_INVALID_VIEW for messages from the runtime itself. */
XGU_API bool xgu_log_poll(int* out_level, const char** out_message, xgu_view_id* out_view);

/* Number of messages dropped because the queue overflowed; resets the counter. */
XGU_API uint32_t xgu_log_dropped_count(void);

/* -------------------------------------------------------------------------- */
/* Rendering                                                                   */
/* -------------------------------------------------------------------------- */

/* The provider chosen for this process (after the graphics device initialised). It
   stays the same while the device is reset. */
XGU_API xgu_provider xgu_render_provider(void);

/* Base event id reserved from IUnityGraphics; add xgu_render_event offsets. 0 outside Unity. */
XGU_API int xgu_render_event_base(void);

/* Callback for CommandBuffer.IssuePluginEventAndData; pass the view id as `data`. */
XGU_API xgu_render_event_fn xgu_get_render_event_func(void);

/* -------------------------------------------------------------------------- */
/* Views                                                                       */
/* -------------------------------------------------------------------------- */

XGU_API xgu_view_id xgu_view_create(const xgu_view_desc* desc);
XGU_API xgu_status xgu_view_destroy(xgu_view_id view);
/* The view keeps its texture, or its pixels, until the next frame is painted in the
   new size. */
XGU_API xgu_status xgu_view_resize(xgu_view_id view, uint32_t width, uint32_t height, float device_pixel_ratio);

/* D3D12 providers: ID3D12Resource* for Texture2D.CreateExternalTexture. NULL for the CPU provider. */
XGU_API void* xgu_view_get_native_texture(xgu_view_id view, uint32_t* out_width, uint32_t* out_height);

/* True when a recorded frame is waiting to be painted; issue XGU_EVT_PAINT for this view. */
XGU_API bool xgu_view_has_pending_frame(xgu_view_id view);

/* Status flags; XGU_ST_TEXTURE_RECREATED is cleared by this call. */
XGU_API uint32_t xgu_view_status(xgu_view_id view);

/* CPU provider: borrow the latest pixel buffer (bottom-up rows, format from the view desc).
   Returns false when no new frame is available. Release before the next acquire. */
XGU_API bool xgu_view_acquire_pixels(xgu_view_id view, const void** out_data, uint32_t* out_size,
                                     uint32_t* out_width, uint32_t* out_height, uint64_t* out_frame_id);
XGU_API void xgu_view_release_pixels(xgu_view_id view);

/* Between the two: where the borrowed pixels differ from those that were borrowed before
   them, for a host that keeps a copy and does not want to take over all of it again. Writes
   up to `capacity` rectangles of x, y, width and height, with y counted from the first row
   of the buffer, which is the bottom one. Returns how many there are: 8 at most, one as
   large as the buffer for the first pixels of a size, and 0 without borrowed pixels. */
XGU_API uint32_t xgu_view_pixels_damage(xgu_view_id view, int32_t* out_rects, uint32_t capacity);

/* -------------------------------------------------------------------------- */
/* Textures of the host in a page                                              */
/* -------------------------------------------------------------------------- */

/* A picture of the host that pages show under a name of its choice:
   <img src="unity:minimap">, background-image: url(unity:minimap). The host
   copies its picture into the texture as often as it likes. New contents redraw
   the place where a page shows the texture, and cost no style, layout or script.

   Contents are RGBA8, encoded as sRGB, multiplied by alpha, bottom row first. */
typedef uint64_t xgu_texture_id;
#define XGU_INVALID_TEXTURE ((xgu_texture_id)0)

/* Transparent until it gets contents. The size is fixed: for a picture of another
   size create another texture and give it the name. */
XGU_API xgu_texture_id xgu_texture_create(uint32_t width, uint32_t height);

/* Pages that show the texture keep it until it loses its name there. */
XGU_API xgu_status xgu_texture_destroy(xgu_texture_id texture);

/* D3D12 providers: the ID3D12Resource* (R8G8B8A8_UNORM, every mip level down to
   1x1) to copy the picture into, all levels of it. Ask before every copy: after a
   reset of the device it is another one, and empty. Issue XGU_EVT_TEXTURE with
   the id after the copy, and XGU_EVT_PAINT for every view that shows the texture
   (xgu_view_shows_texture). NULL for the CPU provider. */
XGU_API void* xgu_texture_get_native(xgu_texture_id texture);

/* CPU provider: the new contents, width * height * 4 bytes without gaps between
   the rows. Copied before the call returns; pages that show the texture are drawn
   again on their own. */
XGU_API xgu_status xgu_texture_set_pixels(xgu_texture_id texture, const void* pixels, uint32_t size);

/* Gives the texture a name in the view's pages, also in those loaded later; the
   texture that had the name loses it. XGU_INVALID_TEXTURE takes the name away.
   One texture may have names in several views. */
XGU_API xgu_status xgu_view_set_texture(xgu_view_id view, const char* name, xgu_texture_id texture);

/* 1 when the view's newest frame shows the texture. While it is 0 there is no need
   to copy anything. */
XGU_API int32_t xgu_view_shows_texture(xgu_view_id view, xgu_texture_id texture);

/* Takes a name the page wants to show and no texture has; each one comes once per
   document. Returns false when there is none. `*out_name` stays valid until the
   next call on this thread. */
XGU_API bool xgu_view_poll_texture_request(xgu_view_id view, const char** out_name);

/* -------------------------------------------------------------------------- */
/* Documents                                                                   */
/* -------------------------------------------------------------------------- */

/* Loads an HTML document. `path` is relative to the view's UI root
   ("UI/MainMenu/index.html"); references that escape the root are rejected.
   Runs asynchronously on the runtime thread; watch xgu_view_load_status and
   xgu_view_get_state. */
XGU_API xgu_status xgu_view_load(xgu_view_id view, const char* path);

/* Loads HTML held in memory. `base_path` (may be NULL) anchors relative
   references such as <script src> and <img src>. */
XGU_API xgu_status xgu_view_load_html(xgu_view_id view, const char* html, const char* base_path);

/* Loads the view's last document again with a fresh JavaScript isolate: the file
   given to xgu_view_load is read anew, HTML given to xgu_view_load_html is run
   again as it was. Images are read anew too. */
XGU_API xgu_status xgu_view_reload(xgu_view_id view);

/* What the view's last frame cost, and how many it has produced. Times are in
   milliseconds and cover the most recent frame only. */
typedef struct xgu_frame_stats {
    uint32_t struct_size;
    uint64_t frames_published; /* frames handed to the renderer */
    uint64_t frames_skipped;   /* ticks that produced nothing */
    double style_ms;
    double layout_ms;
    double paint_ms;  /* recording the display list */
    double raster_ms; /* software provider only; the GPU path is asynchronous */
    /* The rectangle around all that the last frame redrew, in device pixels, and how
       many pixels that were: changes that are far apart are redrawn on their own. */
    int32_t damage_x;
    int32_t damage_y;
    int32_t damage_width;
    int32_t damage_height;
    uint64_t damage_pixels;
} xgu_frame_stats;

XGU_API bool xgu_view_get_stats(xgu_view_id view, xgu_frame_stats* out_stats);

/* Restyles, lays out and records a frame for the view. The host normally does
   not call this: xgu_tick repaints whatever changed. It is here for tools and
   tests that need a frame at a known point. */
XGU_API xgu_status xgu_view_repaint(xgu_view_id view);

/* -------------------------------------------------------------------------- */
/* Input                                                                       */
/* -------------------------------------------------------------------------- */

typedef enum xgu_input_type {
    XGU_INPUT_MOUSE_MOVE = 0,
    XGU_INPUT_MOUSE_DOWN = 1,
    XGU_INPUT_MOUSE_UP = 2,
    XGU_INPUT_WHEEL = 3,
    XGU_INPUT_POINTER_LEAVE = 4, /* the pointer left the view */
    XGU_INPUT_KEY_DOWN = 5,
    XGU_INPUT_KEY_UP = 6,
    XGU_INPUT_TEXT = 7,          /* text the host composed, already final */
    XGU_INPUT_TOUCH_BEGIN = 8,
    XGU_INPUT_TOUCH_MOVE = 9,
    XGU_INPUT_TOUCH_END = 10,
    XGU_INPUT_WINDOW_BLUR = 11   /* the host window lost focus */
} xgu_input_type;

/* Mouse buttons, numbered as the DOM does. */
typedef enum xgu_mouse_button {
    XGU_BUTTON_NONE = -1,
    XGU_BUTTON_LEFT = 0,
    XGU_BUTTON_MIDDLE = 1,
    XGU_BUTTON_RIGHT = 2
} xgu_mouse_button;

/* Bitmask of the buttons currently held, as MouseEvent.buttons reports it. */
enum {
    XGU_BUTTONS_LEFT = 1 << 0,
    XGU_BUTTONS_RIGHT = 1 << 1,
    XGU_BUTTONS_MIDDLE = 1 << 2
};

enum {
    XGU_MOD_ALT = 1 << 0,
    XGU_MOD_CTRL = 1 << 1,
    XGU_MOD_SHIFT = 1 << 2,
    XGU_MOD_META = 1 << 3
};

typedef struct xgu_input_event {
    uint32_t struct_size;
    xgu_input_type type;
    /* Position in CSS pixels from the view's top-left. */
    float x;
    float y;
    /* Wheel movement in CSS pixels (the host converts notches). */
    float delta_x;
    float delta_y;
    int32_t button;   /* xgu_mouse_button */
    uint32_t buttons; /* XGU_BUTTONS_* */
    uint32_t modifiers; /* XGU_MOD_* */
    /* Key events: `key` is the produced value ("a", "Enter", "ArrowLeft"),
       `code` the physical key ("KeyA"). UTF-8, may be NULL. "Enter" without a code is
       the button of a gamepad: it clicks what Enter clicks, and checkboxes and radio
       buttons too. */
    const char* key;
    const char* code;
    /* XGU_INPUT_TEXT: the UTF-8 text to insert. XGU_INPUT_KEY_DOWN of Ctrl+V: the text in
       the clipboard, which the page then pastes; no other key needs it. */
    const char* text;
    int32_t touch_id;
    double time; /* seconds; used for double-click detection */
    bool repeat;
} xgu_input_event;

/* Queues one input event for the view. Processed on the runtime thread, in
   order, before the next frame. Of several mouse moves in a row that are still
   queued only the last is delivered. A paused view gets no input. */
XGU_API xgu_status xgu_view_send_input(xgu_view_id view, const xgu_input_event* event);

/* Moves keyboard focus. Passing XGU_INVALID_VIEW-like empty `element_id` clears
   it; otherwise the element with that id is focused when it can take focus. The
   element then matches :focus-visible, as after a key: this is how a gamepad
   moves the focus. */
XGU_API xgu_status xgu_view_set_focus(xgu_view_id view, const char* element_id);

typedef enum xgu_direction {
    XGU_DIR_UP = 0,
    XGU_DIR_DOWN = 1,
    XGU_DIR_LEFT = 2,
    XGU_DIR_RIGHT = 3
} xgu_direction;

/* Moves keyboard focus one step up, down, left or right (an xgu_direction), as the
   stick or the pad of a gamepad does: to the next element there that can take it, or
   what is around it scrolls. The focused element matches :focus-visible. Queued like
   an input event, and a paused view does nothing. The page hears of it first and may
   do something else (`navbeforefocus`). When there is nothing in that direction the
   host gets an XGU_MSG_NAVIGATE_OUT, to give the keyboard to another view for example. */
XGU_API xgu_status xgu_view_navigate(xgu_view_id view, int32_t direction);

/* -------------------------------------------------------------------------- */
/* Bridge                                                                      */
/* -------------------------------------------------------------------------- */

/* What the page sent. Skip a kind you do not know: there may be more later. */
typedef enum xgu_message_kind {
    XGU_MSG_EMIT = 0, /* Unity.emit(name, ...args): no reply expected */
    XGU_MSG_CALL = 1, /* Unity.call(name, ...args): answer with xgu_view_reply */
    /* A step of the focus found nothing in its direction, whether xgu_view_navigate or
       the page's own navigate() asked for it. `name` is "up", "down", "left" or
       "right", `json` is NULL, and no reply is expected. */
    XGU_MSG_NAVIGATE_OUT = 2,
    /* The page copied something: put it into the clipboard. `json` is an array with the
       text, and no reply is expected. */
    XGU_MSG_CLIPBOARD_WRITE = 3,
    /* navigator.clipboard.readText(): answer with xgu_view_reply, the text as a JSON
       string. A page that is not to know what the player has copied elsewhere gets
       `ok` false and {"name":"NotAllowedError","message":...}. */
    XGU_MSG_CLIPBOARD_READ = 4
} xgu_message_kind;

typedef struct xgu_message {
    uint32_t struct_size;
    xgu_message_kind kind;
    /* Correlates a call or a clipboard read with its reply; zero for the other kinds. */
    uint64_t id;
    /* UTF-8, owned by the runtime. Valid until the next xgu_view_poll_message
       on the same view, so copy what you need before polling again. */
    const char* name;
    /* JSON array of arguments, or NULL when there are none. */
    const char* json;
} xgu_message;

/* Takes the next message the page queued. Returns false when there is none.
   Call from the host's main thread, once per frame until it returns false. */
XGU_API bool xgu_view_poll_message(xgu_view_id view, xgu_message* out_message);

/* Sends an event to the page: every handler registered with Unity.on(name, ...)
   runs on the runtime thread. `json` is a JSON array of arguments (may be NULL). */
XGU_API xgu_status xgu_view_send_event(xgu_view_id view, const char* name, const char* json);

/* Answers an XGU_MSG_CALL or an XGU_MSG_CLIPBOARD_READ, whose `json` is the text
   as a JSON string. `ok` false rejects the page's promise, and `json`
   should then be {"name":...,"message":...,"stack":...}. `json` is a single JSON
   value (may be NULL for undefined). */
XGU_API xgu_status xgu_view_reply(xgu_view_id view, uint64_t id, bool ok, const char* json);

/* Sets a value of the view's state, which its pages read as Unity.state[key] at
   once. The handlers of Unity.watch(key, ...) run in the view's next frame, once
   however often the value changed. `json` is one JSON value, at most as large as
   a message; NULL removes the key. The state belongs to the view: every document
   it loads reads it from its first script on. Setting what is there already does
   nothing. Any thread. */
XGU_API xgu_status xgu_view_set_state(xgu_view_id view, const char* key, const char* json);

/* Messages dropped because a queue was full, since the view was created. */
XGU_API uint64_t xgu_view_bridge_dropped(xgu_view_id view);

/* -------------------------------------------------------------------------- */
/* localStorage                                                                */
/* -------------------------------------------------------------------------- */

/* The file that keeps localStorage between runs of the game, as a UTF-8 path.
   Every page of the process shares one localStorage, as the pages of one site
   do. NULL or "" keeps it in memory until the process ends, which is how it
   starts. What waits to be written goes to the old file first; then the entries
   of the new file replace those in memory, so set it before the pages use
   localStorage. A file that is no localStorage file, or a damaged one, is renamed to
   <file>.broken and the pages start without it. One that cannot be read now, because
   another program has it open, say, or that cannot be renamed, is left as it is, with
   an error in the log: the pages have an empty localStorage that is not saved, and
   the file is tried again every second. Once it can be read, its entries come back,
   also in place of what the pages have set under the same keys in the meantime, and
   the pages hear of them with `storage` events. xgu_clear_local_storage gives up
   what is in such a file. The runtime writes the file at most once a second
   after something changed, when xgu_views_destroy_all runs and at shutdown. A new
   file takes the place of the old one when all of it is on the disk, so neither a
   crash nor a power cut leaves half a file. Any thread, before xgu_initialize too. */
XGU_API xgu_status xgu_set_local_storage_file(const char* utf8_path);

/* Empties localStorage, in memory and, with the next write, in its file. Pages
   that listen get a `storage` event with a null key. Any thread. */
XGU_API void xgu_clear_local_storage(void);

/* Writes localStorage to its file now, when something changed, and returns when it
   is on the disk. Any thread. */
XGU_API void xgu_flush_local_storage(void);

/* -------------------------------------------------------------------------- */
/* JavaScript                                                                  */
/* -------------------------------------------------------------------------- */

/* Compiles and runs `source` in the view's isolate on the runtime thread.
   `origin` names the script in error messages (may be NULL). Uncaught errors
   are logged as XGU_LOG_ERROR ("Uncaught ..."). */
XGU_API xgu_status xgu_view_execute_js(xgu_view_id view, const char* source, const char* origin);

/* A paused view gets no ticks and no input: timers, animations and
   performance.now stand still and go on from there afterwards. Documents still
   load, and messages of the bridge are still delivered. */
XGU_API xgu_status xgu_view_set_paused(xgu_view_id view, bool paused);

/* -------------------------------------------------------------------------- */
/* DevTools                                                                    */
/* -------------------------------------------------------------------------- */

/* Starts the Chrome DevTools endpoint on 127.0.0.1:`port` (0 picks a free
   port). Every view with JavaScript is a target in chrome://inspect, with
   Console, Sources (breakpoints), Profiler and Memory. While a script is
   stopped at a breakpoint its view does not update, and the rest of the host
   keeps running. Requests whose Host is not the loopback address, or that come
   from another site's page (Origin), are refused.
   Fails with XGU_ERR_INTERNAL when the port cannot be bound. */
XGU_API xgu_status xgu_devtools_start(uint16_t port);
XGU_API void xgu_devtools_stop(void);
/* The port in use, or 0 while the endpoint is not running. */
XGU_API uint16_t xgu_devtools_port(void);

/* Writes the devtools:// URL that opens DevTools on this view into `buffer`
   (NUL-terminated, truncated to `capacity`). Returns the length the whole URL
   needs, without the NUL; 0 while the endpoint is not running. */
XGU_API uint32_t xgu_view_devtools_url(xgu_view_id view, char* buffer, uint32_t capacity);

/* The host's own DevTools session on the view, which works without the
   endpoint: sends one Chrome DevTools protocol message (JSON) ... */
XGU_API xgu_status xgu_view_devtools_send(xgu_view_id view, const char* message);
/* ... and takes the next response or notification of any view's host session.
   `*out_message` stays valid until the next call. */
XGU_API bool xgu_devtools_poll(xgu_view_id* out_view, const char** out_message);
XGU_API xgu_view_state xgu_view_get_state(xgu_view_id view);

/* Destroys every view and texture; call from AssemblyReloadEvents.beforeAssemblyReload. */
XGU_API void xgu_views_destroy_all(void);

/* Records a built-in test picture (rounded rect, image, text) as the next frame, to
   try the way to the screen without a page. */
XGU_API xgu_status xgu_view_draw_test_frame(xgu_view_id view);

/* -------------------------------------------------------------------------- */
/* Cheap questions for every frame: none of them waits for the runtime thread  */
/* -------------------------------------------------------------------------- */

/* 1 while an editable text control of the page has the keyboard focus, so the
   host can keep the keys it would otherwise act on. */
XGU_API int32_t xgu_view_is_text_input_focused(xgu_view_id view);

/* 1 when the page wants the pointer at (x, y), in CSS pixels from the view's
   top-left; 0 when a click there belongs to what is behind the view. Any element
   that is visible and not pointer-events: none counts, <html> and <body> only
   when they have a background. Answers for the frame painted last, by the
   elements' bounding rectangles. */
XGU_API int32_t xgu_view_hit_test(xgu_view_id view, float x, float y);

/* What became of the newest xgu_view_load, _load_html or _reload:
     0  nothing was requested yet
     1  it is still queued; xgu_view_get_state may describe the document before
     2  it is being loaded or is the current document; the state is about it
     3  it failed (cannot be read, rejected, nothing to reload); the previous
        document is still there and the reason is in the log. Only when the memory
        ran out while the new document was built, the previous one is gone too */
XGU_API int32_t xgu_view_load_status(xgu_view_id view);

/* 0 once creating the JavaScript runtime has failed for the view's document; the
   page is then drawn without its scripts. Otherwise 1. */
XGU_API int32_t xgu_view_js_available(xgu_view_id view);

/* 1 while there is GPU memory that only a render event can free: the textures of
   closed or resized views, and what is kept for the next frame, once there has been
   none for 2 s (what blurs and layers are drawn into) and for 10 s (the pictures).
   XGU_EVT_PAINT does it along the way; a host that has nothing to paint issues
   XGU_EVT_GC whenever this returns 1. */
XGU_API int32_t xgu_has_pending_garbage(void);

/* The GPU's shader for an effect (a gradient, a blur, a rounded border) is compiled
   when a page first uses it, which takes the render thread 10 to 60 ms. A host that
   has a loading screen gets that over with there: it issues one XGU_EVT_WARM_UP in
   a frame, or several, until this returns 0. Each draws one small picture that
   nobody sees.

   The number of events left. The first call has the pictures made, and an event that
   comes before they are ready does not count, so ask before every one. 0 when all
   are drawn and when there is nothing to do: with the CPU provider, without a
   device, or before xgu_initialize. Starts over after a reset of the device. Any
   thread. */
XGU_API int32_t xgu_warm_up_remaining(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* XPLOIT_GAME_UI_XGU_H */
