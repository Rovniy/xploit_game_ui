#include "core/WarmUp.h"

#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "html/LexborHtmlParser.h"
#include "layout/LayoutEngine.h"
#include "paint/Painter.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>

namespace xgu {
namespace {

// Room for what a shadow or a blur adds around the box: what is cut off at the edge
// of the texture is drawn in another way.
constexpr int kWidth = 400;
constexpr int kHeight = 240;

constexpr const char* kStyle = "<style>html,body{margin:0;color:#fff}"
                               "div,img{position:absolute;left:100px;top:60px;width:200px;height:120px}</style>";

struct Page {
    const char* html;
    // Some shapes take another shader when only a part of them is drawn, which is
    // what a small change on top of them does.
    bool alsoInPart = false;
};

#define XGU_PNG_ALPHA "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAYAAADED76LAAAAEklEQVR42mNwaDjQgA8zjAwFAOTXgAHmQNd5AAAAAElFTkSuQmCC"
#define XGU_PNG_OPAQUE "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAIAAABLbSncAAAAEUlEQVR42mNwaDiAFTEMLQkAYvNgAQlPC90AAAAASUVORK5CYII="

// The usual ones first, for a host that stops early. A page is here because it had
// Skia compile a shader that the ones before it had not, which a
// GrContextOptions::PersistentCache shows: it is asked for each shader once. That
// is also why the lengths are what they are: a blur has one shader for each width
// of its kernel.
constexpr Page kPages[] = {
    {"<div style='background:#48f'></div>"},
    {"<div style='background:#48f;border-radius:20px'></div>", true},
    {"<p>Health 75</p>"},
    {"<div style='border:3px solid #f80;border-radius:12px'></div>", true},
    {"<img src='" XGU_PNG_ALPHA "'>"},
    {"<div style='background:#48f;box-shadow:0 8px 24px rgba(0,0,0,.6);border-radius:14px'></div>"},
    {"<div style='background:linear-gradient(45deg,#f00,#00f)'></div>"},
    {"<div style='background:linear-gradient(#f00,#00f);border-radius:12px'></div>", true},
    {"<div style='background:linear-gradient(#f00,#0f0,#00f)'></div>"},
    {"<div style='background:linear-gradient(#f00,#0f0 30%,#00f);border-radius:9px'></div>", true},
    {"<div style='background:#48f;opacity:.5;border-radius:9px'><p>ab</p><div"
     " style='left:9px;top:9px;width:20px;height:20px;background:#f00'></div></div>"},
    {"<img src='" XGU_PNG_OPAQUE "'>"},
    {"<img src='" XGU_PNG_ALPHA "' style='width:5px;height:5px'>"},
    {"<div style='border:3px solid #f80'></div>", true},
    {"<div style='border-left:3px solid #f80;border-bottom:1px solid #08f'></div>", true},
    {"<div style='border:2px solid #f80;border-radius:50%;width:80px;height:80px'></div>", true},
    {"<div style='background:#48f;box-shadow:0 8px 24px rgba(0,0,0,.6)'></div>"},
    {"<div style='background:#48f;box-shadow:0 1px 3px rgba(0,0,0,.6);border-radius:6px'></div>"},
    {"<div style='background:#48f;box-shadow:0 0 12px #48f;border-radius:50%;width:80px;height:80px'>"
     "</div>"},
    {"<div style='background:#48f;box-shadow:0 1px 2px #000,0 10px 30px"
     " rgba(0,0,0,.45);border-radius:12px'></div>"},
    {"<div style='background:linear-gradient(#58f,#36c);height:32px;width:96px;border:1px solid"
     " #9bf;border-radius:6px;box-shadow:0 2px 4px rgba(0,0,0,.5),inset 0 1px 0 rgba(255,255,255,.4)'>OK"
     "</div>", true},
    {"<div style='background:#48f;box-shadow:0 0 40px #000;border-radius:8px'></div>"},
    {"<div style='background:#48f;box-shadow:inset 0 2px 6px rgba(0,0,0,.6)'></div>", true},
    {"<div style='background:#48f;box-shadow:inset 0 2px 6px rgba(0,0,0,.6);border-radius:12px'></div>"},
    {"<div style='background:#48f;box-shadow:0 0 12px #48f;border-radius:12px 0 12px 0'></div>"},
    {"<img src='" XGU_PNG_OPAQUE "' style='border-radius:12px'>", true},
    {"<img src='" XGU_PNG_OPAQUE "' style='border-radius:50%;width:80px;height:80px'>"},
    {"<div style='background:url(" XGU_PNG_OPAQUE ") center/cover;border-radius:12px'></div>"},
    {"<div style='overflow:hidden;border-radius:50%;width:80px;height:80px'><img src='" XGU_PNG_ALPHA "'"
     " style='left:0;top:0'></div>"},
    {"<img src='" XGU_PNG_ALPHA "' style='transform:rotate(20deg)'>", true},
    {"<img src='" XGU_PNG_ALPHA "' style='opacity:.5'>"},
    {"<div style='opacity:.5;background:linear-gradient(#f00,#00f)'></div>"},
    {"<div style='background:radial-gradient(#ff0,#00f)'></div>"},
    {"<div style='background:radial-gradient(circle at 30%"
     " 30%,#ff0,#00f);border-radius:50%;width:80px;height:80px'></div>", true},
    {"<div style='background:radial-gradient(circle,rgba(255,255,0,.5),transparent 70%)'></div>"},
    {"<div style='background:conic-gradient(#ff0 30%,#00f 0)'></div>"},
    {"<div style='background:conic-gradient(#ff0 30%,rgba(0,0,0,.3)"
     " 0);border-radius:50%;width:80px;height:80px'></div>", true},
    {"<div style='background:#48f;clip-path:polygon(50% 0,100% 100%,0 100%)'></div>", true},
    {"<div style='background:#48f;clip-path:circle(40%)'></div>"},
    {"<div style='background:#48f;mask-image:linear-gradient(#000,transparent)'></div>"},
    {"<div style='background:#48f;mask-image:radial-gradient(circle,#000 50%,transparent)'></div>"},
    {"<div style='mask-image:linear-gradient(transparent,#000 20%,#000 80%,transparent)'><p>Hello</p>"
     "</div>"},
    {"<div style='background:#48f;filter:blur(2px)'></div>"},
    {"<div style='background:#48f;filter:blur(8px)'></div>", true},
    {"<div style='background:#48f;filter:blur(16px)'></div>"},
    {"<div style='backdrop-filter:blur(12px);background:rgba(255,255,255,.1)'></div>"},
    {"<div style='backdrop-filter:blur(4px);background:rgba(255,255,255,.1);border-radius:12px'></div>"},
    {"<div style='backdrop-filter:blur(8px)'></div>"},
    {"<div style='backdrop-filter:blur(20px) saturate(1.4);border-radius:12px'></div>"},
    {"<div style='backdrop-filter:blur(30px)'></div>"},
    {"<div style='background:linear-gradient(#f00,#0f0,#00f,#ff0,#0ff)'></div>"},
    {"<div style='background:linear-gradient(#f00,#0f0,#00f,#ff0,#0ff,#f00,#0f0,#00f,#ff0,#0ff)'></div>"},
    {"<img src='" XGU_PNG_OPAQUE "' style='clip-path:polygon(10% 0,100% 0,90% 100%,0 100%)'>"},
    {"<div style='background:linear-gradient(#f00,#00f);clip-path:polygon(10% 0,100% 0,90% 100%,0 100%)'>"
     "</div>"},
    {"<div style='background:#48f;clip-path:polygon(10% 0,100% 0,90% 100%,0 100%)'>Hello</div>"},
    {"<div style='background:#48f;mask-image:conic-gradient(#000 40%,transparent 0)'></div>"},
    {"<div style='background:#48f;mask-image:url(" XGU_PNG_ALPHA ");mask-size:cover'></div>"},
    {"<div style='background:#48f;filter:blur(1px)'></div>"},
    {"<img src='" XGU_PNG_OPAQUE "' style='filter:blur(4px)'>"},
    {"<div style='background:#48f;filter:blur(3px) brightness(.6)'></div>"},
    {"<img src='" XGU_PNG_ALPHA "' style='filter:drop-shadow(0 2px 4px #000)'>"},
    {"<div style='background:#48f;filter:brightness(1.3)'></div>"},
    {"<div style='backdrop-filter:brightness(.5)'></div>"},
    {"<div style='backdrop-filter:blur(1px)'></div>"},
    {"<div style='backdrop-filter:blur(2px)'></div>"},
    {"<div style='backdrop-filter:blur(3px)'></div>"},
    {"<div style='background:url(" XGU_PNG_ALPHA ")'></div>"},
};

render::DisplayList record(const std::string& html) {
    const RefPtr<dom::Document> document = makeRef<dom::Document>();
    html::LexborHtmlParser parser;
    if (!parser.parseDocument(html, *document)) {
        return {};
    }
    css::StyleEngine style(*document);
    style.reloadStyleSheets();
    style.recalcStyles(static_cast<float>(kWidth), static_cast<float>(kHeight));
    layout::LayoutEngine layout(*document);
    layout.layout(static_cast<float>(kWidth), static_cast<float>(kHeight), 1.0f);
    paint::Painter painter(*document, layout);
    render::DisplayList frame = painter.paint(kWidth, kHeight, 1.0f, 1, true);
    // Not quite everything, as in most frames of a page: clearing a part of a
    // texture takes a shader as well.
    frame.damage = SkIRect::MakeWH(kWidth - 1, kHeight - 1);
    return frame;
}

} // namespace

std::vector<render::DisplayList> recordWarmUpFrames() {
    std::vector<render::DisplayList> frames;
    frames.reserve(static_cast<size_t>(warmUpFrameCount()));
    for (const Page& page : kPages) {
        frames.push_back(record(std::string(kStyle) + page.html));
        if (page.alsoInPart) {
            frames.push_back(frames.back());
            frames.back().damage = SkIRect::MakeXYWH(150, 80, 10, 10); // inside every box
        }
    }
    return frames;
}

int warmUpFrameCount() {
    return static_cast<int>(std::size(kPages) + std::ranges::count_if(kPages, &Page::alsoInPart));
}

} // namespace xgu
