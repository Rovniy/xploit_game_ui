// Implementation of the public C ABI declared in include/xploit_game_ui/xgu.h.

#include <xploit_game_ui/xgu.h>

#include "bridge/QueueBridge.h"
#include "capi/Boundary.h"
#include "core/Log.h"
#include "core/Runtime.h"
#include "core/Storage.h"
#include "devtools/DevToolsHub.h"
#include "render/skia/TestFrame.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

using namespace xgu;

namespace {

void XGU_RENDER_EVENT_CALLBACK(int eventId, void* data) try {
    Runtime::instance().render().handleRenderEvent(eventId, data);
}
XGU_CATCH()

// Without the registry lock: only the host's main thread, which is the caller,
// removes views.
template <typename Function>
bool withView(xgu_view_id id, const Function& fn) {
    View* view = Runtime::instance().views().resolve(static_cast<ViewId>(id));
    if (view) {
        fn(*view);
    }
    return view != nullptr;
}

// The strings a poll hands out have to outlive the call, so the last message is
// kept here until the next poll on the same view.
std::mutex g_polledMutex;
std::unordered_map<xgu_view_id, BridgeMessage> g_polled;

// True when `desc->struct_size` covers `field`. A struct may grow at its end, and a
// host built with an older header passes the smaller one: what it has to contain is
// asked for by the last field of its first version, never by sizeof.
template <typename Struct, typename Field>
bool hasField(const Struct* desc, Field Struct::*field) {
    const auto offset = reinterpret_cast<const char*>(&(desc->*field)) - reinterpret_cast<const char*>(desc);
    return desc->struct_size >= static_cast<uint32_t>(offset) + sizeof(Field);
}

} // namespace

extern "C" {

XGU_API const char* xgu_version(void) { return XGU_VERSION_STRING; }

XGU_API int xgu_ping(void) { return 42; }

XGU_API void xgu_log_test(const char* message) try {
    Log::write(LogLevel::Info, message ? message : "xgu_log_test");
}
XGU_CATCH()

XGU_API xgu_status xgu_initialize(const xgu_init_desc* desc) try {
    RuntimeInitDesc init;
    if (desc) {
        if (desc->struct_size < sizeof(uint32_t)) {
            return XGU_ERR_INVALID_ARGUMENT;
        }
        if (hasField(desc, &xgu_init_desc::log_fn)) {
            init.logCallback = desc->log_fn;
        }
        if (hasField(desc, &xgu_init_desc::log_user)) {
            init.logUser = desc->log_user;
        }
        if (hasField(desc, &xgu_init_desc::data_dir) && desc->data_dir) {
            init.dataDir = desc->data_dir;
        }
        if (hasField(desc, &xgu_init_desc::flags)) {
            init.singleThreaded = (desc->flags & XGU_INIT_SINGLE_THREADED) != 0;
            init.jit = (desc->flags & XGU_INIT_NO_JIT) == 0;
        }
    }
    return Runtime::instance().initialize(init) ? XGU_OK : XGU_ERR_INTERNAL;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API void xgu_shutdown(void) try {
    Runtime::instance().shutdown();
    std::lock_guard lock(g_polledMutex);
    g_polled.clear();
}
XGU_CATCH()

XGU_API bool xgu_is_initialized(void) try {
    return Runtime::instance().initialized();
}
XGU_CATCH(false)

XGU_API void xgu_set_log_callback(xgu_log_fn fn, void* user) try {
    Log::setCallback(fn, user);
}
XGU_CATCH()

XGU_API void xgu_tick(double time_seconds) try {
    Runtime::instance().tick(time_seconds);
}
XGU_CATCH()

XGU_API void xgu_log_queue_enable(bool enabled) try {
    Log::setQueueEnabled(enabled);
}
XGU_CATCH()

XGU_API bool xgu_log_poll(int* out_level, const char** out_message, xgu_view_id* out_view) try {
    static thread_local std::string buffer;
    LogLevel level = LogLevel::Info;
    uint64_t viewId = 0;
    if (!Log::poll(level, buffer, viewId)) {
        return false;
    }
    if (out_level) {
        *out_level = static_cast<int>(level);
    }
    if (out_message) {
        *out_message = buffer.c_str();
    }
    if (out_view) {
        *out_view = static_cast<xgu_view_id>(viewId);
    }
    return true;
}
XGU_CATCH(false)

XGU_API uint32_t xgu_log_dropped_count(void) try {
    return static_cast<uint32_t>(Log::takeDroppedCount());
}
XGU_CATCH(0u)

XGU_API xgu_provider xgu_render_provider(void) try {
    switch (Runtime::instance().render().activeProvider()) {
    case ProviderKind::D3D12External:
        return XGU_PROVIDER_D3D12_EXTERNAL;
    case ProviderKind::D3D12Copy:
        return XGU_PROVIDER_D3D12_COPY;
    case ProviderKind::Cpu:
        return XGU_PROVIDER_CPU;
    case ProviderKind::Auto:
    case ProviderKind::None:
        break;
    }
    return XGU_PROVIDER_NONE;
}
XGU_CATCH(XGU_PROVIDER_NONE)

XGU_API int xgu_render_event_base(void) try {
    return Runtime::instance().render().eventBase();
}
XGU_CATCH(0)

XGU_API xgu_render_event_fn xgu_get_render_event_func(void) { return &XGU_RENDER_EVENT_CALLBACK; }

XGU_API xgu_view_id xgu_view_create(const xgu_view_desc* desc) try {
    if (!desc || !hasField(desc, &xgu_view_desc::name) || desc->width == 0 || desc->height == 0) {
        XGU_LOG_ERROR("xgu_view_create: invalid view description");
        return XGU_INVALID_VIEW;
    }
    ViewDesc view;
    view.width = desc->width;
    view.height = desc->height;
    view.devicePixelRatio = desc->device_pixel_ratio > 0.0f ? desc->device_pixel_ratio : 1.0f;
    view.format = desc->format == XGU_FORMAT_RGBA8 ? TextureFormat::RGBA8 : TextureFormat::BGRA8;
    switch (desc->provider) {
    case XGU_PROVIDER_D3D12_EXTERNAL:
        view.provider = ProviderKind::D3D12External;
        break;
    case XGU_PROVIDER_D3D12_COPY:
        view.provider = ProviderKind::D3D12Copy;
        break;
    case XGU_PROVIDER_CPU:
        view.provider = ProviderKind::Cpu;
        break;
    case XGU_PROVIDER_AUTO:
    case XGU_PROVIDER_NONE:
    default:
        view.provider = ProviderKind::Auto;
        break;
    }
    if (desc->ui_root) {
        view.uiRoot = desc->ui_root;
    }
    if (desc->name) {
        view.name = desc->name;
    }
    return static_cast<xgu_view_id>(Runtime::instance().createView(std::move(view)));
}
XGU_CATCH(XGU_INVALID_VIEW)

XGU_API xgu_status xgu_view_destroy(xgu_view_id view) try {
    {
        std::lock_guard lock(g_polledMutex);
        g_polled.erase(view);
    }
    return Runtime::instance().destroyView(static_cast<ViewId>(view)) ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_resize(xgu_view_id view, uint32_t width, uint32_t height, float dpr) try {
    if (width == 0 || height == 0) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    const bool ok = withView(view, [&](View& v) {
        v.requestResize(width, height, dpr > 0.0f ? dpr : v.devicePixelRatio());
    });
    return ok ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API void* xgu_view_get_native_texture(xgu_view_id view, uint32_t* out_width, uint32_t* out_height) try {
    void* result = nullptr;
    withView(view, [&](View& v) { result = Runtime::instance().render().nativeTexture(v, out_width, out_height); });
    if (!result) {
        if (out_width) *out_width = 0;
        if (out_height) *out_height = 0;
    }
    return result;
}
XGU_CATCH(nullptr)

XGU_API bool xgu_view_has_pending_frame(xgu_view_id view) try {
    bool pending = false;
    withView(view, [&](View& v) { pending = v.mailbox().hasPending(); });
    return pending;
}
XGU_CATCH(false)

XGU_API uint32_t xgu_view_status(xgu_view_id view) try {
    uint32_t status = 0;
    withView(view, [&](View& v) { status = v.readStatus(kStatusTextureRecreated); });
    return status;
}
XGU_CATCH(0u)

XGU_API bool xgu_view_acquire_pixels(xgu_view_id view, const void** out_data, uint32_t* out_size,
                                     uint32_t* out_width, uint32_t* out_height, uint64_t* out_frame_id) try {
    bool ok = false;
    withView(view, [&](View& v) {
        ok = Runtime::instance().render().acquirePixels(v, out_data, out_size, out_width, out_height, out_frame_id);
    });
    return ok;
}
XGU_CATCH(false)

XGU_API void xgu_view_release_pixels(xgu_view_id view) try {
    withView(view, [&](View& v) { Runtime::instance().render().releasePixels(v); });
}
XGU_CATCH()

XGU_API uint32_t xgu_view_pixels_damage(xgu_view_id view, int32_t* out_rects, uint32_t capacity) try {
    render::DamageRegion damage;
    withView(view, [&](View& v) { Runtime::instance().render().borrowedDamage(v, damage); });
    const auto count = static_cast<uint32_t>(damage.rects().size());
    for (uint32_t i = 0; out_rects && i < std::min(count, capacity); ++i) {
        const SkIRect& rect = damage.rects()[i];
        int32_t* out = out_rects + i * 4;
        out[0] = rect.left();
        out[1] = rect.top();
        out[2] = rect.width();
        out[3] = rect.height();
    }
    return count;
}
XGU_CATCH(0u)

XGU_API xgu_texture_id xgu_texture_create(uint32_t width, uint32_t height) try {
    constexpr uint32_t kMaxSize = 16384; // D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION
    if (width == 0 || height == 0 || width > kMaxSize || height > kMaxSize) {
        XGU_LOG_ERROR("xgu_texture_create: %ux%u is not a size a texture can have", width, height);
        return XGU_INVALID_TEXTURE;
    }
    return Runtime::instance().render().createTexture(width, height)->id();
}
XGU_CATCH(XGU_INVALID_TEXTURE)

XGU_API xgu_status xgu_texture_destroy(xgu_texture_id texture) try {
    return Runtime::instance().render().textures().remove(texture) ? XGU_OK : XGU_ERR_INVALID_ARGUMENT;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API void* xgu_texture_get_native(xgu_texture_id texture) try {
    render::RenderSystem& render = Runtime::instance().render();
    const std::shared_ptr<HostTexture> found = render.textures().find(texture);
    return found ? render.nativeTexture(*found) : nullptr;
}
XGU_CATCH(nullptr)

XGU_API xgu_status xgu_texture_set_pixels(xgu_texture_id texture, const void* pixels, uint32_t size) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    const std::shared_ptr<HostTexture> found = Runtime::instance().render().textures().find(texture);
    if (!found || !pixels) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    return Runtime::instance().setTexturePixels(found, pixels, size) ? XGU_OK : XGU_ERR_INVALID_ARGUMENT;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_set_texture(xgu_view_id view, const char* name, xgu_texture_id texture) try {
    if (!name || name[0] == 0) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    std::shared_ptr<HostTexture> found;
    if (texture != XGU_INVALID_TEXTURE) {
        found = Runtime::instance().render().textures().find(texture);
        if (!found) {
            return XGU_ERR_INVALID_ARGUMENT;
        }
    }
    // The runtime thread notices before the next frame.
    const bool ok = withView(view, [&](View& v) { v.hostTextures().set(name, std::move(found)); });
    return ok ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API int32_t xgu_view_shows_texture(xgu_view_id view, xgu_texture_id texture) try {
    const std::shared_ptr<HostTexture> found = Runtime::instance().render().textures().find(texture);
    bool shows = false;
    if (found) {
        withView(view, [&](View& v) { shows = v.mailbox().shows(*found); });
    }
    return shows ? 1 : 0;
}
XGU_CATCH(0)

XGU_API bool xgu_view_poll_texture_request(xgu_view_id view, const char** out_name) try {
    static thread_local std::string buffer;
    bool taken = false;
    withView(view, [&](View& v) { taken = v.hostTextures().takeRequest(buffer); });
    if (taken && out_name) {
        *out_name = buffer.c_str();
    }
    return taken;
}
XGU_CATCH(false)

XGU_API xgu_status xgu_view_load(xgu_view_id view, const char* path) try {
    if (!path || path[0] == 0) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    return Runtime::instance().loadDocument(static_cast<ViewId>(view), std::string(path)) ? XGU_OK
                                                                                          : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_load_html(xgu_view_id view, const char* html, const char* base_path) try {
    if (!html) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    const bool ok = Runtime::instance().loadHtml(static_cast<ViewId>(view), std::string(html),
                                                 base_path ? std::string(base_path) : std::string());
    return ok ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_reload(xgu_view_id view) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    return Runtime::instance().reloadDocument(static_cast<ViewId>(view)) ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

namespace {

// Copies the host's event into the engine's own struct. Strings are copied here
// because the caller's buffers do not outlive the call.
extern "C++" input::InputEvent toInputEvent(const xgu_input_event& source) {
    input::InputEvent event;
    event.type = static_cast<input::InputEventType>(source.type);
    event.x = source.x;
    event.y = source.y;
    event.deltaX = source.delta_x;
    event.deltaY = source.delta_y;
    event.button = source.button;
    event.buttons = source.buttons;
    event.modifiers.alt = (source.modifiers & XGU_MOD_ALT) != 0;
    event.modifiers.ctrl = (source.modifiers & XGU_MOD_CTRL) != 0;
    event.modifiers.shift = (source.modifiers & XGU_MOD_SHIFT) != 0;
    event.modifiers.meta = (source.modifiers & XGU_MOD_META) != 0;
    event.key = source.key ? source.key : "";
    event.code = source.code ? source.code : "";
    event.text = source.text ? source.text : "";
    event.touchId = source.touch_id;
    event.time = source.time;
    event.repeat = source.repeat;
    return event;
}

} // namespace

XGU_API xgu_status xgu_view_send_input(xgu_view_id view, const xgu_input_event* event) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    if (!event || !hasField(event, &xgu_input_event::repeat)) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    if (event->type < XGU_INPUT_MOUSE_MOVE || event->type > XGU_INPUT_WINDOW_BLUR) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    return Runtime::instance().sendInput(static_cast<ViewId>(view), toInputEvent(*event)) ? XGU_OK
                                                                                         : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_set_focus(xgu_view_id view, const char* element_id) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    return Runtime::instance().setFocus(static_cast<ViewId>(view), element_id ? element_id : "") ? XGU_OK
                                                                                                 : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_navigate(xgu_view_id view, int32_t direction) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    if (direction < XGU_DIR_UP || direction > XGU_DIR_RIGHT) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    return Runtime::instance().navigate(static_cast<ViewId>(view), static_cast<input::Direction>(direction))
               ? XGU_OK
               : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

namespace {

extern "C++" xgu_message_kind messageKind(BridgeMessageKind kind) {
    switch (kind) {
    case BridgeMessageKind::Call:
        return XGU_MSG_CALL;
    case BridgeMessageKind::NavigateOut:
        return XGU_MSG_NAVIGATE_OUT;
    case BridgeMessageKind::ClipboardWrite:
        return XGU_MSG_CLIPBOARD_WRITE;
    case BridgeMessageKind::ClipboardRead:
        return XGU_MSG_CLIPBOARD_READ;
    case BridgeMessageKind::Emit:
    case BridgeMessageKind::Send:  // these two
    case BridgeMessageKind::Reply: // go the other way
        break;
    }
    return XGU_MSG_EMIT;
}

} // namespace

XGU_API bool xgu_view_poll_message(xgu_view_id view, xgu_message* out_message) try {
    if (!Runtime::instance().initialized() || !out_message || !hasField(out_message, &xgu_message::json)) {
        return false;
    }
    BridgeMessage message;
    if (!Runtime::instance().pollMessage(static_cast<ViewId>(view), message)) {
        return false;
    }
    std::lock_guard lock(g_polledMutex);
    BridgeMessage& held = g_polled[view];
    held = std::move(message);
    out_message->kind = messageKind(held.kind);
    out_message->id = held.id;
    out_message->name = held.name.c_str();
    out_message->json = held.json.empty() ? nullptr : held.json.c_str();
    return true;
}
XGU_CATCH(false)

XGU_API xgu_status xgu_view_send_event(xgu_view_id view, const char* name, const char* json) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    if (!name || name[0] == 0) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    return Runtime::instance().sendEvent(static_cast<ViewId>(view), name, json ? json : "") ? XGU_OK
                                                                                           : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_reply(xgu_view_id view, uint64_t id, bool ok, const char* json) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    if (id == 0) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    return Runtime::instance().reply(static_cast<ViewId>(view), id, ok, json ? json : "") ? XGU_OK
                                                                                         : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_set_state(xgu_view_id view, const char* key, const char* json) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    if (!key || key[0] == 0 || (json && std::strlen(json) > xgu::bridge::QueueBridge::kMaxPayloadBytes)) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    std::optional<std::string> value;
    if (json) {
        value = std::string(json);
    }
    return Runtime::instance().setState(static_cast<ViewId>(view), key, std::move(value)) ? XGU_OK
                                                                                        : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API uint64_t xgu_view_bridge_dropped(xgu_view_id view) try {
    if (!Runtime::instance().initialized()) {
        return 0;
    }
    View* resolved = Runtime::instance().views().resolve(static_cast<ViewId>(view));
    return resolved ? static_cast<uint64_t>(resolved->bridge().droppedCount()) : 0;
}
XGU_CATCH(0u)

XGU_API bool xgu_view_get_stats(xgu_view_id view, xgu_frame_stats* out_stats) try {
    if (!Runtime::instance().initialized() || !out_stats || !hasField(out_stats, &xgu_frame_stats::damage_height)) {
        return false;
    }
    View* resolved = Runtime::instance().views().resolve(static_cast<ViewId>(view));
    if (!resolved) {
        return false;
    }
    const View::FrameStats stats = resolved->frameStats();
    out_stats->frames_published = stats.published;
    out_stats->frames_skipped = stats.skipped;
    out_stats->style_ms = stats.styleMs;
    out_stats->layout_ms = stats.layoutMs;
    out_stats->paint_ms = stats.paintMs;
    out_stats->raster_ms = stats.rasterMs;
    out_stats->damage_x = stats.damageX;
    out_stats->damage_y = stats.damageY;
    out_stats->damage_width = stats.damageWidth;
    out_stats->damage_height = stats.damageHeight;
    if (hasField(out_stats, &xgu_frame_stats::damage_pixels)) {
        out_stats->damage_pixels = stats.damagePixels;
    }
    return true;
}
XGU_CATCH(false)

XGU_API xgu_status xgu_view_repaint(xgu_view_id view) try {
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    return Runtime::instance().repaintView(static_cast<ViewId>(view)) ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_view_execute_js(xgu_view_id view, const char* source, const char* origin) try {
    if (!source) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    const bool ok = Runtime::instance().executeJavaScript(static_cast<ViewId>(view), std::string(source),
                                                          origin ? std::string(origin) : std::string("<execute_js>"));
    return ok ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_status xgu_devtools_start(uint16_t port) try {
    return devtools::DevToolsHub::instance().start(port) ? XGU_OK : XGU_ERR_INTERNAL;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API void xgu_devtools_stop(void) try {
    devtools::DevToolsHub::instance().stop();
}
XGU_CATCH()

XGU_API uint16_t xgu_devtools_port(void) try {
    return devtools::DevToolsHub::instance().port();
}
XGU_CATCH(uint16_t{0})

XGU_API uint32_t xgu_view_devtools_url(xgu_view_id view, char* buffer, uint32_t capacity) try {
    const std::string url = devtools::DevToolsHub::instance().frontendUrl(static_cast<devtools::TargetId>(view));
    if (buffer && capacity > 0) {
        const size_t count = std::min<size_t>(url.size(), capacity - 1);
        std::memcpy(buffer, url.data(), count);
        buffer[count] = '\0';
    }
    return static_cast<uint32_t>(url.size());
}
XGU_CATCH(0u)

XGU_API xgu_status xgu_view_devtools_send(xgu_view_id view, const char* message) try {
    if (!message) {
        return XGU_ERR_INVALID_ARGUMENT;
    }
    if (!Runtime::instance().initialized()) {
        return XGU_ERR_NOT_INITIALIZED;
    }
    if (!Runtime::instance().views().resolve(static_cast<ViewId>(view))) {
        return XGU_ERR_INVALID_VIEW;
    }
    devtools::DevToolsHub::instance().sendFromHost(static_cast<devtools::TargetId>(view), message);
    return XGU_OK;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API bool xgu_devtools_poll(xgu_view_id* out_view, const char** out_message) try {
    static thread_local std::string buffer;
    devtools::TargetId target = 0;
    if (!devtools::DevToolsHub::instance().pollHost(target, buffer)) {
        return false;
    }
    if (out_view) {
        *out_view = static_cast<xgu_view_id>(target);
    }
    if (out_message) {
        *out_message = buffer.c_str();
    }
    return true;
}
XGU_CATCH(false)

XGU_API xgu_status xgu_view_set_paused(xgu_view_id view, bool paused) try {
    const bool ok = withView(view, [&](View& v) { v.setPaused(paused); });
    return ok ? XGU_OK : XGU_ERR_INVALID_VIEW;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API xgu_view_state xgu_view_get_state(xgu_view_id view) try {
    xgu_view_state state = XGU_STATE_DESTROYED;
    withView(view, [&](View& v) {
        state = v.paused() ? XGU_STATE_PAUSED : static_cast<xgu_view_state>(static_cast<int>(v.state()));
    });
    return state;
}
XGU_CATCH(XGU_STATE_DESTROYED)

XGU_API xgu_status xgu_set_local_storage_file(const char* utf8_path) try {
    LocalStorage::instance().setFile(utf8_path && *utf8_path ? pathFromUtf8(utf8_path) : std::filesystem::path());
    return XGU_OK;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API void xgu_clear_local_storage(void) try {
    LocalStorage::instance().clear(XGU_INVALID_VIEW, {});
}
XGU_CATCH()

XGU_API void xgu_flush_local_storage(void) try {
    LocalStorage::instance().flush();
}
XGU_CATCH()

XGU_API void xgu_views_destroy_all(void) try {
    Runtime::instance().destroyAllViews();
    Runtime::instance().render().textures().removeAll();
    std::lock_guard lock(g_polledMutex);
    g_polled.clear();
}
XGU_CATCH()

XGU_API xgu_status xgu_view_draw_test_frame(xgu_view_id view) try {
    xgu_status status = XGU_ERR_INVALID_VIEW;
    withView(view, [&](View& v) {
        render::DisplayList frame = render::recordTestFrame(static_cast<int>(v.width()), static_cast<int>(v.height()),
                                                            v.devicePixelRatio(), v.nextFrameId());
        if (!frame.valid()) {
            status = XGU_ERR_INTERNAL;
            return;
        }
        v.mailbox().publish(std::move(frame));
        Runtime::instance().render().paintIfCpu(v);
        status = XGU_OK;
    });
    return status;
}
XGU_CATCH(XGU_ERR_INTERNAL)

XGU_API int32_t xgu_view_is_text_input_focused(xgu_view_id view) try {
    int32_t focused = 0;
    withView(view, [&](View& v) { focused = v.textInputFocused() ? 1 : 0; });
    return focused;
}
XGU_CATCH(0)

XGU_API int32_t xgu_view_hit_test(xgu_view_id view, float x, float y) try {
    int32_t hit = 0;
    withView(view, [&](View& v) { hit = v.wantsPointerAt(x, y) ? 1 : 0; });
    return hit;
}
XGU_CATCH(0)

XGU_API int32_t xgu_view_load_status(xgu_view_id view) try {
    int32_t status = 0;
    withView(view, [&](View& v) { status = static_cast<int32_t>(v.loadStatus()); });
    return status;
}
XGU_CATCH(0)

XGU_API int32_t xgu_view_js_available(xgu_view_id view) try {
    int32_t available = 0;
    withView(view, [&](View& v) { available = v.javaScriptAvailable() ? 1 : 0; });
    return available;
}
XGU_CATCH(0)

XGU_API int32_t xgu_has_pending_garbage(void) try {
    return Runtime::instance().hasPendingGarbage() ? 1 : 0;
}
XGU_CATCH(0)

XGU_API int32_t xgu_warm_up_remaining(void) try {
    return Runtime::instance().warmUpRemaining();
}
XGU_CATCH(0)

} // extern "C"
