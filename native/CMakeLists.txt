cmake_minimum_required(VERSION 3.28)

# The package manifest is the one place the version is written down.
set(XGU_PACKAGE_JSON "${CMAKE_CURRENT_SOURCE_DIR}/../unity/Packages/com.xploit.game_ui/package.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${XGU_PACKAGE_JSON}")
file(READ "${XGU_PACKAGE_JSON}" XGU_PACKAGE_MANIFEST)
string(JSON XGU_VERSION GET "${XGU_PACKAGE_MANIFEST}" version) # may end in "-beta.1", say
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" XGU_VERSION_NUMBER "${XGU_VERSION}")

project(xploit_game_ui
    VERSION ${XGU_VERSION_NUMBER}
    DESCRIPTION "HTML/CSS/JS game UI runtime for Unity (native core)"
    LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Global settings
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# There are no modules to look for. With the scan ninja 1.13 skips an object whose list of
# headers it has lost, says that the build is done, and links the old object.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)

# Unity and the V8 NuGet binaries use the dynamic CRT (/MD, /MDd).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# RelWithDebInfo is what ships, for the sake of the .pdb, but CMake tunes it for
# debugging: only functions marked inline are inlined, and the linker leaves the
# incremental-link padding and the dead code in.
if(MSVC)
    foreach(language C CXX)
        string(REPLACE "/Ob1" "/Ob2" CMAKE_${language}_FLAGS_RELWITHDEBINFO
            "${CMAKE_${language}_FLAGS_RELWITHDEBINFO}")
    endforeach()
    foreach(kind EXE SHARED)
        string(REGEX REPLACE "/INCREMENTAL(:[A-Z]+)?" "" CMAKE_${kind}_LINKER_FLAGS_RELWITHDEBINFO
            "${CMAKE_${kind}_LINKER_FLAGS_RELWITHDEBINFO}")
        string(APPEND CMAKE_${kind}_LINKER_FLAGS_RELWITHDEBINFO " /INCREMENTAL:NO /OPT:REF /OPT:ICF")
    endforeach()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
file(MAKE_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})

option(XGU_BUILD_TESTS "Build unit and golden tests" ON)
option(XGU_BUILD_TOOLS "Build xgu_cli and xgu_host" ON)
option(XGU_BUILD_UNITY_PLUGIN "Build the Unity plugin DLL (xploit_game_ui.dll)" ON)

# Inlining across files makes a frame a few percent cheaper, and linking takes 30 s and more
# instead of 5. So it is for what is released (tools/build.ps1 -Ltcg), not for every build.
option(XGU_LTCG "Link-time code generation in the optimized configurations" OFF)
if(XGU_LTCG)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)

# ---------------------------------------------------------------------------
# Dependencies (vcpkg manifest: native/vcpkg.json; V8 via NuGet)
# ---------------------------------------------------------------------------
find_package(unofficial-skia CONFIG REQUIRED)
find_package(lexbor CONFIG REQUIRED)
find_package(yoga CONFIG REQUIRED)
include(FetchV8Nuget) # -> xgu_v8, XGU_V8_RUNTIME_FILES, xgu_add_v8_runtime_copy()

# ---------------------------------------------------------------------------
# Common compile settings
# ---------------------------------------------------------------------------
add_library(xgu_settings INTERFACE)
target_compile_features(xgu_settings INTERFACE cxx_std_20)
target_compile_definitions(xgu_settings INTERFACE
    UNICODE _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
    # A std::mutex as newer compilers make it crashes at the first lock with an older
    # msvcp140.dll. The runtime has to live long enough to say so (core/CppRuntime.h).
    _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR
    XGU_VERSION_STRING="${XGU_VERSION}")
if(MSVC)
    target_compile_options(xgu_settings INTERFACE
        /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc /bigobj
        /external:W0 # silence warnings from SYSTEM includes (V8, Skia)
        /wd4100 # unreferenced formal parameter
        /wd4201 # nameless struct/union (D3D12 headers)
    )
endif()
target_include_directories(xgu_settings INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ---------------------------------------------------------------------------
# Skia wrapper target (adds the definitions the Ganesh/D3D headers expect)
# ---------------------------------------------------------------------------
add_library(xgu_skia INTERFACE)
target_link_libraries(xgu_skia INTERFACE
    unofficial::skia::modules::skparagraph
    unofficial::skia::modules::skshaper
    unofficial::skia::modules::skunicode_icu
    unofficial::skia::modules::skunicode_core
    unofficial::skia::skia)
target_compile_definitions(xgu_skia INTERFACE SK_GANESH SK_DIRECT3D)
target_link_libraries(xgu_skia INTERFACE d3d12 dxgi dxguid)

# ---------------------------------------------------------------------------
# Core: interfaces, view registry, logging, runtime thread
# ---------------------------------------------------------------------------
add_library(xgu_core STATIC
    src/bridge/QueueBridge.cpp
    src/bridge/StateStore.cpp
    src/core/Atom.cpp
    src/core/AssetLoader.cpp
    src/core/CppRuntime.cpp
    src/core/Crew.cpp
    src/core/DataUrl.cpp
    src/core/HostTexture.cpp
    src/core/JsonText.cpp
    src/core/Log.cpp
    src/core/Storage.cpp
    src/core/ViewRegistry.cpp
    src/core/RuntimeThread.cpp)
target_link_libraries(xgu_core PUBLIC xgu_settings xgu_skia)

# ---------------------------------------------------------------------------
# DOM: own node tree, HTML parsing through lexbor, selector matching
# ---------------------------------------------------------------------------
# dom/, html/ and css/Selector* are mutually dependent (innerHTML parses, the
# parser builds nodes, selectors inspect them), so they form one target.

# The style sheet every page starts from, compiled into the engine as a byte array.
set(XGU_USER_AGENT_CSS ${CMAKE_CURRENT_SOURCE_DIR}/src/css/userAgent.css)
set(XGU_USER_AGENT_HEADER ${CMAKE_CURRENT_BINARY_DIR}/generated/css/UserAgentCss.h)
add_custom_command(
    OUTPUT ${XGU_USER_AGENT_HEADER}
    COMMAND ${CMAKE_COMMAND} -DOUTPUT=${XGU_USER_AGENT_HEADER} -DNAMESPACE=xgu::css::embedded
            "-DINPUTS=${XGU_USER_AGENT_CSS}" -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    DEPENDS ${XGU_USER_AGENT_CSS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    COMMENT "Embedding the user agent style sheet"
    VERBATIM)

add_library(xgu_dom STATIC
    ${XGU_USER_AGENT_HEADER}
    src/dom/Node.cpp
    src/dom/Element.cpp
    src/dom/Document.cpp
    src/dom/Event.cpp
    src/dom/EventTarget.cpp
    src/dom/TextControl.cpp
    src/dom/FormControls.cpp
    src/dom/Canvas.cpp
    src/dom/Serializer.cpp
    src/html/HtmlTags.cpp
    src/html/LexborHtmlParser.cpp
    src/css/Selector.cpp
    src/css/SelectorMatcher.cpp
    src/css/Properties.cpp
    src/css/PropertyTable.cpp
    src/css/CssValue.cpp
    src/css/Grid.cpp
    src/css/Tokenizer.cpp
    src/css/MediaQuery.cpp
    src/css/SupportsCondition.cpp
    src/css/ValueParser.cpp
    src/css/PropertyValues.cpp
    src/css/Shorthands.cpp
    src/css/Parser.cpp
    src/css/Serialize.cpp
    src/css/Animation.cpp
    src/css/Blend.cpp
    src/css/Animator.cpp
    src/css/ComputedStyle.cpp
    src/css/ValueText.cpp
    src/css/RuleIndex.cpp
    src/css/ValueConversion.cpp
    src/css/ComputeStyle.cpp
    src/css/StyleEngine.cpp)
target_link_libraries(xgu_dom PUBLIC xgu_core PRIVATE lexbor::lexbor_static)
target_include_directories(xgu_dom PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

# ---------------------------------------------------------------------------
# Text and layout: skparagraph for inline content, Yoga for boxes
# ---------------------------------------------------------------------------
# Paint lives here too: layout needs intrinsic image sizes and paint needs the
# box tree, so splitting them would only create a dependency cycle.
add_library(xgu_layout STATIC
    src/text/PlainUnicode.cpp
    src/text/ShapedTexts.cpp
    src/text/FontManager.cpp
    src/text/InlineContent.cpp
    src/layout/LayoutBox.cpp
    src/layout/LayoutEngine.cpp
    src/layout/GridLayout.cpp
    src/layout/Scrollbars.cpp
    src/paint/BoxGeometry.cpp
    src/paint/ImageCache.cpp
    src/paint/KeptPicture.cpp
    src/paint/Canvas2D.cpp
    src/paint/CanvasPath.cpp
    src/paint/CanvasStyle.cpp
    src/paint/CanvasText.cpp
    src/paint/Painter.cpp
    src/input/ElementGeometry.cpp
    src/input/HitTester.cpp
    src/input/InputRouter.cpp
    src/input/SpatialNavigation.cpp)
# LayoutBox.h exposes YGNodeRef, so Yoga is part of the public interface.
target_link_libraries(xgu_layout PUBLIC xgu_dom xgu_skia yoga::yogacore)

# ---------------------------------------------------------------------------
# Render: Skia Ganesh D3D12 context, texture providers, test frame
# ---------------------------------------------------------------------------
add_library(xgu_render STATIC
    src/render/RenderSystem.cpp
    src/render/skia/D3D12GrContext.cpp
    src/render/skia/D3D12TextureProvider.cpp
    src/render/skia/CpuTextureProvider.cpp
    src/render/skia/HostImageCanvas.cpp
    src/render/skia/ScaledImages.cpp
    src/render/skia/TestFrame.cpp)
target_link_libraries(xgu_render PUBLIC xgu_core xgu_skia)

# ---------------------------------------------------------------------------
# JavaScript: V8 platform + per-view runtime
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# DevTools: the local Chrome DevTools endpoint and the session hub
# ---------------------------------------------------------------------------
add_library(xgu_devtools STATIC
    src/devtools/WebSocket.cpp
    src/devtools/DevToolsHub.cpp
    src/devtools/DevToolsServer.cpp)
target_link_libraries(xgu_devtools PUBLIC xgu_core PRIVATE ws2_32)

# The scripts every page gets before its own (URL, URLSearchParams, matchMedia, StorageEvent,
# Image), compiled into the engine as byte arrays.
set(XGU_BUILTIN_SCRIPTS ${CMAKE_CURRENT_SOURCE_DIR}/src/js/v8/builtins/url.js
                        ${CMAKE_CURRENT_SOURCE_DIR}/src/js/v8/builtins/media.js
                        ${CMAKE_CURRENT_SOURCE_DIR}/src/js/v8/builtins/storage.js
                        ${CMAKE_CURRENT_SOURCE_DIR}/src/js/v8/builtins/image.js
                        ${CMAKE_CURRENT_SOURCE_DIR}/src/js/v8/builtins/errors.js)
set(XGU_BUILTINS_HEADER ${CMAKE_CURRENT_BINARY_DIR}/generated/js/BuiltinScripts.h)
add_custom_command(
    OUTPUT ${XGU_BUILTINS_HEADER}
    COMMAND ${CMAKE_COMMAND} -DOUTPUT=${XGU_BUILTINS_HEADER} -DNAMESPACE=xgu::js::builtins
            "-DINPUTS=${XGU_BUILTIN_SCRIPTS}" -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    DEPENDS ${XGU_BUILTIN_SCRIPTS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFiles.cmake
    COMMENT "Embedding the built-in page scripts"
    VERBATIM)

add_library(xgu_js STATIC
    ${XGU_BUILTINS_HEADER}
    src/js/v8/V8Platform.cpp
    src/js/v8/Inspector.cpp
    src/js/v8/V8Runtime.cpp
    src/js/v8/BindingSupport.cpp
    src/js/v8/CanvasBindings.cpp
    src/js/v8/ClipboardBindings.cpp
    src/js/v8/ComputedStyleText.cpp
    src/js/v8/DomBindings.cpp
    src/js/v8/ErrorReports.cpp
    src/js/v8/EventBindings.cpp
    src/js/v8/FormBindings.cpp
    src/js/v8/GeometryBindings.cpp
    src/js/v8/ResizeObservers.cpp
    src/js/v8/NodeBindings.cpp
    src/js/v8/StyleBindings.cpp
    src/js/v8/WindowBindings.cpp
    src/js/v8/Timers.cpp
    src/js/v8/UnityBindings.cpp)
# The DOM bindings read box geometry for getBoundingClientRect and the scroll
# properties, so they need the layout tree.
target_link_libraries(xgu_js PUBLIC xgu_core xgu_dom xgu_layout xgu_devtools xgu_v8)
target_include_directories(xgu_js PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

# ---------------------------------------------------------------------------
# Runtime aggregate (process singleton wiring core + render + js)
# ---------------------------------------------------------------------------
add_library(xgu_runtime STATIC
    src/core/HitMap.cpp
    src/core/Runtime.cpp
    src/core/View.cpp
    src/core/WarmUp.cpp)
target_link_libraries(xgu_runtime PUBLIC xgu_core xgu_dom xgu_layout xgu_render xgu_js)

# The C ABI implementation is compiled into every host (DLL, tools, tests).
set(XGU_CAPI_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/capi/CApi.cpp)

# V8 runtime files (DLLs, icudtl.dat) next to every binary in bin/.
xgu_add_v8_runtime_copy(xgu_v8_runtime "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")

# ---------------------------------------------------------------------------
# Unity plugin DLL
# ---------------------------------------------------------------------------
# The Unity headers ship with the editor under the Unity Companion License and
# are not redistributed here, so the plugin target only exists once they are found.
include(UnityPluginAPI)

if(XGU_BUILD_UNITY_PLUGIN AND NOT XGU_UNITY_PLUGIN_API_FOUND)
    message(STATUS "Skipping the Unity plugin DLL: no Unity Native Plugin API headers.")
endif()

if(XGU_BUILD_UNITY_PLUGIN AND XGU_UNITY_PLUGIN_API_FOUND)
    add_library(xploit_game_ui SHARED
        ${XGU_CAPI_SOURCES}
        src/platform/unity/UnityPlugin.cpp)
    target_compile_definitions(xploit_game_ui PRIVATE XGU_BUILDING_DLL)
    target_include_directories(xploit_game_ui PRIVATE ${XGU_UNITY_PLUGIN_API_INCLUDE})
    target_link_libraries(xploit_game_ui PRIVATE xgu_runtime)
    add_dependencies(xploit_game_ui xgu_v8_runtime)
    set_target_properties(xploit_game_ui PROPERTIES
        OUTPUT_NAME xploit_game_ui
        PREFIX "")
endif()

# In the tools and the tests a page can run on the main thread, which then needs as much
# stack as RuntimeThread::kStackBytes gives it in the game.
function(xgu_set_page_stack target)
    if(MSVC)
        target_link_options(${target} PRIVATE /STACK:16777216)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Tools
# ---------------------------------------------------------------------------
if(XGU_BUILD_TOOLS)
    add_executable(xgu_cli
        ${XGU_CAPI_SOURCES}
        tools/xgu_cli/main.cpp)
    target_compile_definitions(xgu_cli PRIVATE XGU_STATIC)
    target_link_libraries(xgu_cli PRIVATE xgu_runtime)
    add_dependencies(xgu_cli xgu_v8_runtime)
    xgu_set_page_stack(xgu_cli)

    add_executable(xgu_host
        ${XGU_CAPI_SOURCES}
        src/platform/standalone/main.cpp)
    target_compile_definitions(xgu_host PRIVATE XGU_STATIC)
    target_link_libraries(xgu_host PRIVATE xgu_runtime)
    add_dependencies(xgu_host xgu_v8_runtime)
    xgu_set_page_stack(xgu_host)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(XGU_BUILD_TESTS)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
    add_executable(xgu_tests
        ${XGU_CAPI_SOURCES}
        tests/unit/CApiTest.cpp
        tests/unit/ViewRegistryTest.cpp
        tests/unit/TestFrameTest.cpp
        tests/unit/V8RuntimeTest.cpp
        tests/unit/NoJitTest.cpp
        tests/unit/AtomTest.cpp
        tests/unit/AssetLoaderTest.cpp
        tests/unit/CppRuntimeTest.cpp
        tests/unit/CrewTest.cpp
        tests/unit/DomTest.cpp
        tests/unit/HtmlParserTest.cpp
        tests/unit/SelectorTest.cpp
        tests/unit/DocumentLoadTest.cpp
        tests/unit/CssParserTest.cpp
        tests/unit/PropertyTableTest.cpp
        tests/unit/StyleEngineTest.cpp
        tests/unit/StyleInvalidationTest.cpp
        tests/unit/LayoutTest.cpp
        tests/unit/GridTest.cpp
        tests/unit/StorageTest.cpp
        tests/unit/CanvasTest.cpp
        tests/unit/ImageEventsTest.cpp
        tests/unit/StyleLayoutPipelineTest.cpp
        tests/unit/BoxGeometryTest.cpp
        tests/unit/PaintTest.cpp
        tests/unit/TextColorTest.cpp
        tests/unit/GoldenImageTest.cpp
        tests/unit/InputTest.cpp
        tests/unit/SpatialNavigationTest.cpp
        tests/unit/TextControlTest.cpp
        tests/unit/BridgeTest.cpp
        tests/unit/ClipboardTest.cpp
        tests/unit/TimerTest.cpp
        tests/unit/ScrollTest.cpp
        tests/unit/GradientTest.cpp
        tests/unit/EffectsTest.cpp
        tests/unit/DamageRegionTest.cpp
        tests/unit/AnimationTest.cpp
        tests/unit/DamageTest.cpp
        tests/unit/IncrementalRenderTest.cpp
        tests/unit/LivePageTest.cpp
        tests/unit/FrameMailboxTest.cpp
        tests/unit/RuntimeThreadTest.cpp
        tests/unit/CpuProviderTest.cpp
        tests/unit/ScaledImagesTest.cpp
        tests/unit/D3D12ProviderTest.cpp
        tests/unit/HostTextureTest.cpp
        tests/unit/ImageCacheTest.cpp
        tests/unit/FontManagerTest.cpp
        tests/unit/PlainUnicodeTest.cpp
        tests/unit/ShapedTextsTest.cpp
        tests/unit/DevToolsTest.cpp
        tests/unit/DomApiTest.cpp
        tests/unit/ErrorEventsTest.cpp
        tests/unit/ResizeObserverTest.cpp
        tests/unit/MediaQueryTest.cpp
        tests/unit/UnityMockTest.cpp
        tests/unit/StateTest.cpp
        tests/unit/PageUrlTest.cpp
        tests/unit/DataUrlTest.cpp
        tests/unit/GcTest.cpp
        tests/unit/StressTest.cpp)
    target_compile_definitions(xgu_tests PRIVATE
        XGU_STATIC
        XGU_TESTDATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/testdata")
    target_link_libraries(xgu_tests PRIVATE xgu_runtime GTest::gtest GTest::gtest_main)
    add_dependencies(xgu_tests xgu_v8_runtime)
    xgu_set_page_stack(xgu_tests)
    include(GoogleTest)
    # The longest takes some seconds. One that hangs would keep CI for the 25 minutes of ctest.
    gtest_discover_tests(xgu_tests PROPERTIES TIMEOUT 300)
endif()
