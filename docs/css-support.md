# HTML / CSS / DOM support matrix

Status values: **done** — implemented and covered by tests; **partial** — implemented
with the caveats named beside it; **later** — outside the current scope.

This is the honest list. Everything the engine does not do is written down, either
in a table row or in [Documented deviations](#documented-deviations-from-browsers)
at the bottom.

## HTML elements

The parser (lexbor) understands any HTML5. This table is about what the engine
lays out and paints.

| Element | Status | Notes |
|---|---|---|
| `html`, `head`, `body` | done | |
| `div`, `p`, `ul`, `li` | done | list markers are not drawn |
| `span`, `label` | done | inline elements get events, `:hover` and a geometry of their own; a `label` passes the click and the focus on to its control, named by `for` or nested |
| `img` | done | PNG/JPEG/WebP, from a file or a `data:` URL, and textures of the game with `unity:name`; the size of the picture, or `width` and `height` as attributes or rules; `load` and `error` events, `complete`, `decode()`, `naturalWidth`, `naturalHeight`, and `new Image(width, height)` (see 51) |
| `button` | done | inline-block, user-agent styles, focusable; its content is halfway between top and bottom; Enter and Space click it; a `disabled` one gets no clicks |
| `input` | done | `type=text`, `password` and the other text types; `type=checkbox` and `radio` are switched by a click, Space or their label, and draw nothing of their own: style them with `:checked`; `placeholder`, `value`, `disabled`, `readonly`, `maxlength`; `input` and `change` events |
| `textarea` | done | multi-line, `pre-wrap`; scrolls along with the caret |
| `script` | done | inline and `src`, also a `data:` URL, in document order; one that a script inserts runs too, see [deviation 9](#documented-deviations-from-browsers); `load` and `error` events; `type="module"` is not supported |
| `link rel=stylesheet`, `style` | done | the `url()` in a sheet from a file are relative to that file, as in a browser; `href` may be a `data:` URL; a sheet may be added, changed and removed at run time; `disabled` switches a sheet off; `media` takes a [media query](#media-queries), as `@media` does |
| `template` | done | its content is in `content`, apart from the document; `innerHTML` reads and replaces it |
| `canvas` | done | the `2d` context, see [DOM and JavaScript API](#dom-and-javascript-api); the bitmap is `width` by `height` pixels, 300 by 150 without them, and its box is that size unless CSS sizes it; a box sized by CSS in one direction keeps the ratio of the bitmap, and the bitmap is stretched to the box as a picture is; setting `width` or `height`, even to the same value, clears the bitmap and the state of the context (see 50) |
| `table`, `select`, `video`, `iframe` | later / not planned | |

## CSS properties

| Property | Status | Notes |
|---|---|---|
| `width`, `height`, `min-*`, `max-*` | done | px, %, em, rem, vw, vh, auto |
| `aspect-ratio` | done | a number, `16 / 9` or `auto` |
| `object-fit` | done | fill, contain, cover, none, scale-down |
| `margin`, `padding` (and the per-side longhands) | done | no margin collapsing; `margin: auto` centres, positioned boxes between two insets included |
| `border` (and per-side), `border-radius` | done | sides may differ in width and colour, with round corners too; `solid`, and `dashed`, `dotted`, `double` when all sides are alike |
| `position`, `top/right/bottom/left`, `inset` | done | static, relative, absolute, fixed |
| `z-index` | done | stacking contexts per CSS 2.1 Appendix E, for drawing and for the pointer |
| `display` | done | block, inline, inline-block, flex, grid, inline-grid, none, contents |
| `flex-direction`, `flex-wrap`, `justify-content`, `align-items`, `align-self`, `align-content` | done | |
| `flex`, `flex-grow`, `flex-shrink`, `flex-basis` | done | |
| `gap`, `row-gap`, `column-gap` | done | in a flex container and in a grid; also by the old names `grid-gap`, `grid-row-gap` and `grid-column-gap` |
| `grid-template-columns`, `grid-template-rows` | done | lengths, percentages, `fr`, `auto`, `min-content`, `max-content`, `minmax()`, `fit-content()`, `repeat()` with a number, `auto-fill` or `auto-fit`, and line names in brackets; `getComputedStyle` gives the size of every track in pixels, as a browser does; see [deviation 48](#documented-deviations-from-browsers) |
| `grid-template-areas`, `grid-template` | done | areas by name, `.` for an empty cell; an area also names the lines around it, `main-start` and `main-end` |
| `grid-auto-columns`, `grid-auto-rows`, `grid-auto-flow` | done | the size of implicit tracks; `row`, `column` and `dense` |
| `grid-row`, `grid-column`, `grid-area`, and `grid-row-start` and the other longhands | done | a line by number, negative ones too, by name or by area, `span` with a number, `auto`; see [deviation 48](#documented-deviations-from-browsers) |
| `justify-items`, `justify-self`, `place-items`, `place-self`, `place-content` | done | in a grid: `start`, `end`, `center`, `stretch`, `normal`, `left`, `right`, `self-start`, `self-end`; `justify-content` and `align-content` place the tracks, `align-items` and `align-self` the items in their areas, and `margin: auto` centres an item in its area |
| `grid` | not supported | write `grid-template` and `grid-auto-flow` |
| `order` | later | items go in the order of the document, in a flex container and in a grid |
| `background-color`, `background-image`, `background-size`, `background-position`, `background-repeat` | done | several layers separated by commas, the first on top, and the colour under all of them; the lists of size, position and repeat start again to cover the images, as in a browser; PNG/JPEG/WebP, from a file or a `data:` URL, and textures of the game with `url(unity:name)`; `cover`, `contain` or an explicit size; repeats through a shader; a gradient fills the box, see [deviation 33](#documented-deviations-from-browsers) |
| `linear-gradient`, `radial-gradient`, `conic-gradient` in `background-image`, `background`, `mask-image` and `mask` | done | an angle or `to <side>`; `at <position>` for radial and conic ones, `from <angle>` for conic ones; colour stops positioned in per cent, in a conic gradient also by angle, with one position or two; `currentColor`; see [deviation 33](#documented-deviations-from-browsers) |
| `filter` | done | `blur`, `brightness`, `contrast`, `drop-shadow`, `grayscale`, `hue-rotate`, `invert`, `opacity`, `saturate`, `sepia`, in any order and number; no `url()` |
| `backdrop-filter` | partial | the same functions, applied to what the page has painted behind the element; the game behind the page is not filtered, see [deviation 39](#documented-deviations-from-browsers) |
| `clip-path` | done | `circle`, `ellipse`, `inset` with `round`, `polygon`; clips the pointer as well; no `path()` and no `url()` |
| `mask-image`, `mask-size`, `mask-position`, `mask-repeat` | done | one layer, whose alpha counts: a gradient, an image, or a texture of the game with `url(unity:name)`; see [deviation 40](#documented-deviations-from-browsers) |
| `color`, `opacity` | done | |
| `box-shadow` | done | outer and `inset` shadows (offset, blur, spread), several separated by commas, the first on top; outer ones are clipped out of the border box |
| `outline`, `outline-width`, `outline-style`, `outline-color`, `outline-offset` | done | around the border box, following its round corners, inside it with a negative offset; takes no room; drawn last in its stacking context, so over what comes after the element; `solid`, `dashed`, `dotted`, `double`, and `auto` drawn solid |
| `font-family`, `font-size`, `font-weight`, `font-style` | done | system fonts through DirectWrite, plus `fonts/` under the UI root and `@font-face` with TrueType or OpenType, in a file or a `data:` URL; a generic family is the default font (see 52) |
| `line-height` | done | a number, a length, a percentage or `normal`; a number is inherited as a factor; half of the room it leaves is above the text and half below; a line is at least as high as that of its block, also when the text on it is smaller |
| `vertical-align` | done | `baseline`, `top`, `middle`, `bottom`, for inline-blocks, images and other boxes in a line |
| `text-align`, `text-decoration`, `text-transform`, `letter-spacing` | done | |
| `text-shadow` | done | several shadows separated by commas, the first on top; offsets, blur and colour (`currentColor` when omitted, taken from the text it is under); inherited |
| `white-space` | done | normal, nowrap, pre, pre-wrap, pre-line |
| `text-overflow: ellipsis` | done | with `nowrap` and `overflow: hidden` |
| `transform`, `transform-origin` | done | translate/scale/rotate/skew/matrix; a percentage in `translate` is of the element's own border box; visual only, layout is unaffected |
| `overflow` | done | visible, hidden, scroll, auto; clipped to the rounded padding box, wheel scrolling chains to the ancestor |
| `box-sizing`, `visibility`, `pointer-events`, `cursor` | done | |
| `scrollbar-width`, `scrollbar-color` | done | `auto` is a thumb 4px wide, 8px under the pointer, `thin` 2px and 6px, `none` draws none; the colours of the thumb and the track, inherited. The thumb drags with the mouse or a finger; see [deviation 25](#documented-deviations-from-browsers) |
| `content` | done | for `::before` and `::after`: strings and `attr()`, one after another, `normal` and `none`; `counter()`, `url()` and the quotes are not supported |
| `transition`, `@keyframes` and `animation`, with their longhands | done | `linear`, `ease`, `ease-in`, `ease-out`, `ease-in-out`, `cubic-bezier()`; direction, iteration count, `forwards`/`backwards`/`both` |
| custom properties (`--name`) and `var(--name, fallback)` | done | inherited; in any property, in shorthands and in keyframes; a value that turns out invalid leaves the property unset and logs a warning |
| `float`, `clear` | later | |

## Selectors

| Selector | Status |
|---|---|
| type, `.class`, `#id`, `*` | done |
| descendant (` `), child (`>`), siblings (`+`, `~`) | done |
| attribute `[a]`, `[a=v]`, `[a~=v]`, `[a\|=v]`, `[a^=v]`, `[a$=v]`, `[a*=v]`, and the `i` flag | done |
| `:checked`, `:root`, `:empty` | done |
| `:disabled`, `:enabled`, `:required`, `:optional`, `:read-only`, `:read-write`, `:placeholder-shown` | done; on form controls only, but for `:read-only`, see [deviation 54](#documented-deviations-from-browsers) |
| `:valid`, `:invalid`, `:in-range`, `:default`, `:indeterminate` and the like | not supported: a form is not validated |
| `:hover`, `:active`, `:focus`, `:focus-within` | done |
| `:focus-visible` | done; as browsers guess it, see [deviation 45](#documented-deviations-from-browsers) |
| `:first-child`, `:last-child`, `:only-child`, `:nth-child()`, `:nth-last-child()` | done |
| `:first-of-type`, `:last-of-type`, `:only-of-type`, `:nth-of-type()`, `:nth-last-of-type()` | done |
| `:not()`, `:is()`, `:where()` | done; an entry of `:is()` and `:where()` that is not supported is left out, and the rest of the list still counts |
| `:has()`, `:scope`, `:target`, `:lang()`, `:any-link`, `:nth-child(2 of .item)` | not supported; a selector that names one is left out of its rule, and `querySelector()` throws |
| escapes in names (`.w-1\/2`, `.md\:flex`, `#\31 0`) | done |
| `::before`, `::after`, also `:before` and `:after` | done; at the end of a selector, see [deviation 46](#documented-deviations-from-browsers) |
| other pseudo-elements (`::placeholder`, `::marker`, `::selection`, `::first-line`) | not supported; a selector that names one is left out of its rule |

## Units and values

| Category | Support |
|---|---|
| Lengths | `px`, `%`, `em`, `rem`, `vw`, `vh`, `vmin`, `vmax`, `auto`, `none`, a unitless `0`; `pt/pc/in/cm/mm` convert to px |
| `calc()` | `+`, `-`, `*`, `/`, parentheses and nesting, over lengths, numbers and percentages, mixed too: `calc(100% - 20px)`; see [deviation 11](#documented-deviations-from-browsers) |
| `min()`, `max()`, `clamp()` | over lengths or numbers, `calc()` and one another, without percentages: `clamp(12px, 2vw, 20px)`; see [deviation 11](#documented-deviations-from-browsers) |
| Strings | `"..."` and `'...'`, with escapes: `"\2022"` is a bullet, `"\f101"` a glyph of an icon font |
| Colours | `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa`, `rgb()`, `rgba()`, `hsl()`, `hsla()`, `currentcolor`, `transparent`, and the 148 named colours |
| Numbers | `line-height`, `flex-grow`, `flex-shrink`, `opacity` (and `%`), `z-index`, `font-weight` |
| Angles | `deg`, `rad`, `grad`, `turn`, in `transform` functions, gradients and `hue-rotate()` |
| `transform` functions | `translate/translateX/translateY`, `scale/scaleX/scaleY`, `rotate`, `skew/skewX/skewY`, `matrix`; no 3D and no `perspective` |
| Global keywords | `inherit`, `initial`, `unset`, for every property and shorthand; `revert` does what `unset` does |

## Media queries

| Feature | Status | Notes |
|---|---|---|
| `@media`, nested too, and `media` on `<style>` and `<link>` | done | a resize of the view, or a new `DevicePixelRatio`, that changes an answer restyles the page in the same frame; `@keyframes` inside `@media` count while it matches |
| Media types and logic | done | `all` and `screen` match, `print` and the other types never do; `only`, `not`, `and`, `or`, parentheses, and lists separated by commas |
| `width`, `height`, `aspect-ratio`, `orientation`, `resolution` | done | in the CSS pixels of the view, so `DevicePixelRatio` changes them; `min-` and `max-`, and ranges: `(width >= 600px)`, `(400px <= width < 800px)`; `em` and `rem` are 16px, as in a browser |
| `hover`, `pointer`, `prefers-color-scheme`, `prefers-reduced-motion`, `color` and the like | fixed values | see [deviation 47](#documented-deviations-from-browsers) |
| `window.matchMedia`, `MediaQueryList` (`matches`, `media`, the `change` event, `onchange`, `addListener`, `removeListener`) and `MediaQueryListEvent` | done | `change` comes when a resize changes the answer; see [deviation 47](#documented-deviations-from-browsers) |

## Other at-rules

| Rule | Status | Notes |
|---|---|---|
| `@supports` | done | `not`, `and`, `or`, parentheses, `(property: value)` and `selector()`; a declaration is supported when the engine takes it, so `(float: left)` is not; an unknown function, as `font-tech()`, is not supported either; a condition that cannot be parsed leaves the rule out, with a warning |
| `CSS.supports(property, value)`, `CSS.supports(condition)` | done | the same answers for a script; a condition may be a declaration without parentheses, `CSS.supports('display: grid')`. `CSS` has nothing else: no `CSS.escape()` |
| `@layer` | done | a statement that gives the order (`@layer reset, base, theme;`), blocks, blocks without a name, layers in layers (`@layer menu { @layer buttons { } }` is `@layer menu.buttons { }`); one order for all sheets of the page, a layer stands where it is named first; rules in no layer win over all of them, `!important` turns the order round; `@keyframes` follow their layers, `@font-face` does not. There is no `revert-layer` |
| `@import` | not supported | left out, with a warning: give the page a `<link>` for each sheet |
| nested rules, `&` | not supported | `.menu { & .item { } }` leaves the inner rule out, with a warning; the declarations of `.menu` count |
| other at-rules (`@container`, `@property`, `@scope`, `@page`) | not supported | the block is left out, with a warning |

More than 32 at-rules one in another are too many: what is in them is left out, with a
warning.

## Shorthands

Shorthands expand to longhands while parsing, so declaration order behaves as it
does in a browser: `margin`, `padding`, `inset`, `border`,
`border-{top,right,bottom,left}`, `border-width/style/color`, `border-radius`,
`flex`, `flex-flow`, `gap`, `grid-template`, `grid-row`, `grid-column`, `grid-area`, `place-items`,
`place-self`, `place-content`, `overflow`, `background`, `mask`, `font`, `text-decoration`, `outline`.

`filter`, `backdrop-filter`, `clip-path`, `mask` and the longhands of `mask` also go by
their names with `-webkit-`.

## DOM and JavaScript API

| API | Status |
|---|---|
| `document.getElementById`, `querySelector`, `querySelectorAll`, `createElement`, `createTextNode`, `createComment`, `new Text()`, `new Comment()`, `new DocumentFragment()` | done |
| `document.documentElement`, `head`, `body`, `title`, `URL`, `documentURI`, `baseURI`, `currentScript`, `readyState`, `defaultView`, `hasFocus`, `getElementsByClassName`, `getElementsByTagName`, `createDocumentFragment`, `elementFromPoint` | done |
| `Element`: `id`, `className`, `classList` (add/remove/toggle/replace/contains/item/forEach/length/value), `dataset`, `getAttribute`/`setAttribute`/`removeAttribute`/`hasAttribute`/`toggleAttribute`/`getAttributeNames`, `textContent`, `innerText` (the same as `textContent`), `innerHTML`, `outerHTML`, `children`, `childNodes`, `childElementCount`, `parentNode`, `parentElement`, `firstChild`/`lastChild`/`nextSibling`/`previousSibling` and their `Element` variants, `appendChild`, `insertBefore`, `removeChild`, `replaceChild`, `append`, `prepend`, `before`, `after`, `replaceWith`, `replaceChildren`, `insertAdjacentHTML`/`insertAdjacentElement`/`insertAdjacentText`, `cloneNode`, `remove`, `contains`, `closest`, `matches`, `attributes`, `tagName`, `nodeType`, `nodeName`, `isConnected` | done |
| Properties that mirror an attribute: `title`, `hidden`, `tabIndex`, `lang`, `dir`, and on their elements `type`, `name`, `placeholder`, `disabled`, `readOnly`, `required`, `maxLength`, `src`, `alt`, `href`, `htmlFor` | done; `src` and `href` read as absolute URLs, as in a browser (see 44) |
| `Element.style` (camelCase properties, shorthands, custom properties, `setProperty` with a priority, `getPropertyValue`, `removeProperty`, `cssText`) | done; an invalid value is ignored and logged once |
| `getComputedStyle` | done for the properties in the table above; lengths in px, percentages as they were written except for `width` and `height` |
| `getBoundingClientRect`, `getClientRects` | done, transforms included (plain objects, not live `DOMRect`s) |
| `scrollTop`, `scrollLeft`, `scrollWidth`, `scrollHeight`, `clientWidth`, `clientHeight`, `clientLeft`, `clientTop`, `offsetWidth`, `offsetHeight`, `offsetLeft`, `offsetTop`, `offsetParent` | done |
| `scrollTo`, `scrollBy`, `scrollIntoView` | done (no smooth scrolling; `behavior: smooth` is ignored) |
| `addEventListener`/`removeEventListener`/`dispatchEvent`, `Event` (`preventDefault`, `stopPropagation`, `stopImmediatePropagation`, `target`, `currentTarget`, `eventPhase`, `composedPath`), `CustomEvent`, `MouseEvent`, `KeyboardEvent`, `InputEvent`, `FocusEvent`, `WheelEvent`, `TransitionEvent`, `AnimationEvent`, `NavigationEvent` and their constructors, `document.createEvent` with `initEvent`, the `capture` and `once` options, listener objects with `handleEvent` | done |
| `onclick` and the other `on*` handlers, as attributes and as properties, `<body onload>` included | done |
| `error`, `unhandledrejection` and `rejectionhandled` of the window, `window.onerror` with its five arguments, `ErrorEvent`, `PromiseRejectionEvent`, `reportError` | done, for the errors of scripts, listeners, handlers, timers, animation frames, observers and `Unity.on` alike; `preventDefault()`, or `true` from `window.onerror`, keeps the error out of the Unity Console (see 53) |
| `window`: `innerWidth`, `innerHeight`, `devicePixelRatio`, `self`, `navigator.userAgent`, `queueMicrotask`, `structuredClone`, `matchMedia`, `CSS.supports` | done; `matchMedia` is in [Media queries](#media-queries), `CSS.supports` in [Other at-rules](#other-at-rules) |
| `URL` (`searchParams`, `canParse`, `parse`, every setter) and `URLSearchParams` | done, as the URL standard has them; a host that is not ASCII is written in Punycode without the rest of the IDNA mapping; no `URL.createObjectURL` |
| `localStorage`, `sessionStorage`, the `storage` event, `StorageEvent` | done; one `localStorage` for the whole game, kept in a file the game names, and a `sessionStorage` for each view (see 49) |
| `setTimeout`/`setInterval`/`clearTimeout`/`clearInterval`, `requestAnimationFrame`/`cancelAnimationFrame`, `performance.now` | done |
| `console.log/warn/error/info/debug` → the Unity Console | done |
| The rest of `console` (`table`, `group`, `time`, `count`, `assert`, `dir`, `trace`) | done (V8's own; its text reaches the Unity Console) |
| Chrome DevTools: Console, Sources (breakpoints), Profiler, Memory | done (`WebDevTools`, `chrome://inspect`); no Elements or Styles panel |
| `element.focus()` (with `preventScroll`), `element.blur()`, `element.click()`, `document.activeElement` | done; a dispatched `click` event switches a checkbox and follows a label like a real one |
| `input`/`textarea`: `value`, `defaultValue`, `checked`, `selectionStart`, `selectionEnd`, `setSelectionRange`, `select()` | done |
| `Unity.emit`, `Unity.on`, `Unity.off`, `Unity.call` (returns a Promise), `Unity.state`, `Unity.watch` | done; the values of `Unity.state` are frozen |
| `HTMLCanvasElement`: `width`, `height`, `getContext('2d')`, `toDataURL` | done; the same context every time; any other type gives `null`; `toDataURL` gives a PNG, or a JPEG or WebP when asked for one (see 50) |
| `CanvasRenderingContext2D`: `canvas`, `save`, `restore`, `reset`, `getContextAttributes`; `scale`, `rotate`, `translate`, `transform`, `setTransform`, `getTransform`, `resetTransform`; `clearRect`, `fillRect`, `strokeRect`; `beginPath`, `closePath`, `moveTo`, `lineTo`, `quadraticCurveTo`, `bezierCurveTo`, `arcTo`, `arc`, `ellipse`, `rect`, `roundRect`, and `fill` (`nonzero`, `evenodd`), `stroke`, `clip`, `isPointInPath`, `isPointInStroke` with the current path or a `Path2D`; `createLinearGradient`, `createRadialGradient`, `createConicGradient`, `createPattern`; `drawImage` (with 3, 5 or 9 arguments), `imageSmoothingEnabled`, `imageSmoothingQuality`; `getImageData`, `putImageData` (with a dirty rectangle), `createImageData`; `fillText`, `strokeText` (with `maxWidth`), `measureText`, `font`, `textAlign`, `textBaseline`, `direction`, `letterSpacing`, `wordSpacing`; `fillStyle`, `strokeStyle`, `lineWidth`, `lineCap`, `lineJoin`, `miterLimit`, `setLineDash`, `getLineDash`, `lineDashOffset`, `globalAlpha`, `globalCompositeOperation` (every operation and blend mode), `shadowColor`, `shadowBlur`, `shadowOffsetX`, `shadowOffsetY` | done; a style is a colour, any colour CSS takes, a `CanvasGradient` or a `CanvasPattern`; a picture is an `<img>` or another `<canvas>`; text is one line, shaped as the text of the page is; a value a browser ignores is ignored, and a missing argument throws a `TypeError` (see 50) |
| `CanvasGradient` (`addColorStop`) | done; the colours are interpolated without premultiplying, as browsers do on a canvas, so a gradient to `transparent` darkens on the way; a stop added after the gradient was set as a style counts |
| `CanvasPattern` (`setTransform`) | done; `repeat`, `repeat-x`, `repeat-y` and `no-repeat`, and a picture that is a canvas is taken as it is then |
| `ImageData`: `new ImageData(width, height)`, `new ImageData(data, width, height)`, `width`, `height`, `data`, `colorSpace` | done; `data` is a `Uint8ClampedArray` of RGBA without premultiplied alpha (see 50) |
| `Path2D`: `new Path2D()`, `new Path2D(path)`, `new Path2D(svgPathData)`, `addPath` (with a matrix), and the methods of a path, `roundRect` included | done; an error in the SVG path data leaves the path empty (see 50) |
| Canvas: `filter`, `fontKerning`, `fontStretch`, `fontVariantCaps`, `textRendering`, `toBlob` | later |
| `ResizeObserver` (`observe` with the `box` option, `unobserve`, `disconnect`) and `ResizeObserverEntry` (`target`, `contentRect`, `contentBoxSize`, `borderBoxSize`, `devicePixelContentBoxSize`) | done; the sizes are compared after layout and before paint, and what a callback changes is laid out again and painted in the same frame |
| `MutationObserver`, `IntersectionObserver`, custom elements | later |
| `fetch`, `XMLHttpRequest`, `WebSocket`, `history`, `location`, ES modules | not planned; the globals are `undefined`, and the first use logs a warning |

## Events and input

| Feature | Status | Notes |
|---|---|---|
| Mouse: `mousedown`, `mouseup`, `click`, `dblclick`, `mousemove`, `mouseover`, `mouseout`, `mouseenter`, `mouseleave`, `contextmenu` | done | `click` fires on the common ancestor of the press and the release; `dblclick` within 500 ms and 4 px; while a button is held, moves and the release outside the view go to `<html>`; hover follows what moves or scrolls under a resting pointer, and content that is replaced under it leaves the elements around it hovered, without another `mouseenter`; `contextmenu` comes with the release of the right button, the Menu key or Shift+F10 |
| Wheel: `wheel` | done | `deltaMode` is always 0 (pixels); the host converts notches |
| Keyboard: `keydown`, `keyup` | done | delivered to the focused element, or to `body`; `key` is the character on the player's layout, `code` the physical key; a held key repeats with `repeat` set; preventing the default of a character key also keeps the character out of the field; Enter and Space click the focused control; an Enter that the game sends without a `code`, for a gamepad, also clicks checkboxes and radio buttons |
| Text: `beforeinput`, `input`, `change` | done | `change` fires on blur, and on Enter in a single-line field |
| Focus: `focus`, `blur`, `focusin`, `focusout` | done | a press moves focus to the nearest focusable ancestor; Tab and Shift+Tab walk through the focusable elements, `tabindex` included, and the arrow keys through the radio buttons of a group; only an element that is shown takes the focus, and one that gets hidden or disabled gives it up |
| Directions, as a gamepad has them: `window.navigate('up')`, `'down'`, `'left'`, `'right'`, and `navbeforefocus` | done | after CSS Spatial Navigation: the focus goes to the next focusable element in that direction, or what is around it scrolls; the page can cancel the event and send the focus elsewhere; the arrow keys do not do it by themselves; see [deviation 56](#documented-deviations-from-browsers) |
| Page: `DOMContentLoaded`, `load`, `resize`, `scroll` | done | `scroll` is fired at the box and does not bubble; what scripts scroll is reported at the beginning of the next frame, once for each box |
| `transitionend`, `animationstart`, `animationend` | done | with `propertyName` or `animationName`, and `elapsedTime`; transitions of an element that started together report their end in the order of their names; `ontransitionend`, `onanimationstart` and `onanimationend` too |
| `:hover`, `:active`, `:focus`, `:focus-within`, `:focus-visible` | done | the state is set on the whole ancestor chain, `:focus-visible` only on the focused element |
| Editing in `input`/`textarea` | done | insertion, Backspace/Delete, arrows, Home/End, word by word with Ctrl, Shift selection, Ctrl+A, caret placement by mouse, drag selection, a word with a double and everything with a triple click, password masking, placeholder; text that does not fit scrolls along with the caret; an emoji or a letter with its accents counts as one character; the text of a `readonly` field can be selected |
| Touch | partial | the first finger is mirrored to the mouse; multi-touch and `TouchEvent` are not delivered |
| Clipboard, IME composition, undo/redo | not planned | Unity delivers text that is already composed |

## Animation

| Feature | Status | Notes |
|---|---|---|
| `transition: <property> <duration> [<easing>] [<delay>]` | done | several transitions separated by commas; `all` covers every animatable property |
| `@keyframes` with `from`/`to` and percentages | done | a keyframe may have an `animation-timing-function` of its own; keyframes go through the cascade, so units, `var()` and `currentColor` behave as they do anywhere else; every property moves between the keyframes that name it, and starts or ends at the element's own value where `0%` or `100%` does not |
| `animation: <name> <duration> [<easing>] [<delay>] [<count>] [<direction>] [<fill>]` | done | `infinite`, `reverse`, `alternate`, `alternate-reverse`, `forwards`, `backwards`, `both` |
| Animatable properties | done | `opacity`, colours (`color`, `background-color`, border colours), lengths (sizes, spacing, offsets, radii, `font-size`, `letter-spacing`, `gap`), `transform`, `filter`, `backdrop-filter`, `clip-path`, `flex-grow`, `flex-shrink`, `outline-width`, `outline-color`, `outline-offset`, `visibility` (visible until the end while either end is, so it can accompany a fade) |

## Libraries

A library runs if it needs nothing beyond the tables above. These were tried, with
a component that has state, a list, an event handler and, where there is one, the
template compiler:

| Library | |
|---|---|
| Vue 3.5, Vue 2.7, petite-vue 0.4 | work |
| Preact 10, with hooks and htm | works |
| Alpine 3 | does not work: it needs `MutationObserver` |

Load the library with a plain `<script src>` from the UI root, in the build made for
a `<script>` tag (`.global.js`, `.iife.js` or `.umd.js`); the bundle of a build tool
works as long as it is one file and not an ES module.

## Documented deviations from browsers

1. There is no margin collapsing between blocks.
2. There is no `float` or `clear`.
3. A block inside an inline element (`<span><div>`) is laid out as an inline-block in its line.
4. An inline element (`span`) paints its background, border and `border-radius` line by line; horizontal padding, borders and margins take room in the line, vertical ones do not. `background-image: url()`, `box-shadow`, `outline`, `opacity`, `transform` and `position: relative` need a box: use `display: inline-block`.
5. `overflow: hidden` also clips absolutely positioned descendants.
6. `display: block` is implemented as a Yoga column flex container, so percentage heights behave as they do inside a flex container.
7. List markers (`list-style`) are not drawn.
8. `childNodes`, `children` and `querySelectorAll` return JavaScript arrays (with `item()`) rather than live `NodeList`/`HTMLCollection` objects. Those of `childNodes` and `children` are frozen; a list does not follow later changes of the tree, so read the property again. `attributes` is a copy in the same way.
9. `<script type="module">` is not supported and logs a warning; `document.write` does not exist. A script that another script puts into the document runs before `load` while the page is loading, and at the start of the next frame later on; in a browser an inline one runs at once. One that comes with `innerHTML` does not run, as in a browser.
10. `<html>` is laid out at the viewport size, so the root element covers the whole surface. In a browser the height of `html` is the height of its content. For UI the former is more convenient: hit testing works across the whole area. The background of `<html>`, or of `<body>` when `<html>` has none, fills the view as it does in a browser; gradients and images in it are sized to the view.
11. `pt/pc/in/cm/mm` convert to pixels at 96 dpi. `min()`, `max()` and `clamp()` take no percentage, and a declaration with one is skipped with a warning: write `width: 100%; max-width: 600px` for `min(100%, 600px)`. Inside `calc()` they are not supported. A `calc()` that adds a percentage to a length, in a size, a margin, a padding or an inset, is resolved against the containing block of the last layout, and the layout runs again in the same frame when that has another size; `getComputedStyle` gives a margin or an inset of that kind as `calc(10% - 5px)`, where a browser gives pixels. Between px and a percentage a transition goes through `calc()`, as in a browser.
12. `border-radius` with the `/` form (elliptical corners) is not supported; the first set of radii is used.
13. A shorthand can be written through `element.style` (`style.background = '#0b1220'`), but reading it back returns an empty string, because shorthands are not reassembled from longhands. Read the longhand instead (`style.backgroundColor`).
14. `border-image` is not supported. `dashed`, `dotted` and `double` borders are drawn `solid` when the sides differ.
15. `window` and `document` are the same event target: a listener added on `window` runs at the document, in the order of registration, with `this` set to `window`. There is no separate `Window` object above `document`, and `load` and `resize` reach listeners on `document` too.
16. The caret does not blink. Blinking would mean repainting twice a second for every focused field; for game UI that is wasted work, so the caret is simply visible while the field has focus.
17. Tab goes round and round within the page: after the last focusable element comes the first one again, because there is no browser around the page to hand the focus to.
18. `AbortSignal` in the options of `addEventListener` is not supported: the `signal` is ignored with a warning. `passive` is accepted and changes nothing.
19. `checked` and the `checked` attribute are one and the same: switching a checkbox changes the attribute, so `[checked]` and `:checked` always agree.
20. Bridge arguments travel as JSON, so `JSON.stringify` rules apply: functions and `undefined` inside an array become `null`, as do `NaN` and `Infinity`, and a cyclic structure rejects the call. C# objects go through `JsonUtility`, which writes the fields of `[Serializable]` types and no properties; a type that loses all its data that way arrives as `{}`, with a warning in the Console.
21. A C# enum reaches the page as the name of the value, not as a number, because comparing by name reads better in JavaScript. On the way back a name counts in any case, and so does the number.
22. Timers run at most once per frame, from `xgu_tick`. The page clock advances with the host clock (`Time.unscaledTimeAsDouble` in Unity) and stops while the view is paused. After a slow frame, an interval skips missed deadlines and resumes on its original schedule. `setTimeout(fn, 0)` waits for the next tick, even in a newly inserted script or a resize listener. Use `clearTimeout` or `clearInterval` for timers and `cancelAnimationFrame` for frame callbacks.
23. `setTimeout`/`setInterval` accept a function only. The string-of-code form is not supported, because the runtime does not expose `eval` to outside code.
24. `performance.now()` counts from the view's first frame, not from process start, and gives the time of the frame: it does not move while a script runs. The timestamps of `requestAnimationFrame`, `event.timeStamp`, the timers and the CSS animations are on the same clock, which stops with a paused view, and a page run at a fixed rate, as `xgu_cli render --frames` does, draws the same picture every time. To measure a script use `console.time()` or `Date.now()`, which run on; a loop that waits for `performance.now()` to pass a moment never ends.
25. The scrollbar is a thumb over the content, as overlay scrollbars are: it takes no room in the layout and has no buttons. The pointer takes the thumb in a strip 12px wide along the edge, as long as the thumb; a press there drags it and fires no `mousedown`, `mousemove`, `mouseup` or `click`, where Chrome sends `mousedown` to the scrolling element. A press on the track away from the thumb goes to the page and does not scroll by a page, as it does in a browser. `scrollbar-width` and `scrollbar-color` style it; `::-webkit-scrollbar` and the other pseudo-elements of WebKit are not supported, and Chrome ignores them too where `scrollbar-width` or `scrollbar-color` is set.
26. Scrolling is instant: `behavior: 'smooth'` in `scrollTo`/`scrollBy`/`scrollIntoView` is ignored, and smoothness is left to your own animation.
27. `getBoundingClientRect` and `getClientRects` return plain objects with fields rather than `DOMRect`s, computed at the moment of the call.
28. Animations and transitions advance per frame, recomputed once a frame on the host clock, with no separate thread. Their resolution is one frame, and a `transition` shorter than a frame takes effect immediately.
29. Of the animation events there are `transitionend`, `animationstart` and `animationend`, fired in the frame it happens in; there are no `transitionstart`, `animationiteration`, `animationcancel` and the like. `animation-play-state` is not supported.
30. One animation per element: of a comma-separated list in `animation` the first is used. A list in `transition` is supported.
31. `transform` is interpolated function by function when both ends list the same functions, or one of them is `none`, as in a browser. Otherwise the two matrices are blended element-wise rather than decomposed into translation, rotation and scale, which shows when the ends also rotate by different angles.
32. `filter` is interpolated function by function, and `clip-path` between two shapes of one kind, with the same number of points in a `polygon`; anything else switches at the midpoint. `steps()` easing is not supported.
33. A gradient always fills the whole box: `background-size`, `background-position` and `background-repeat`, and the same of `mask`, count for images only. `radial-gradient` takes an optional `circle`/`ellipse` and a centre; its size (`closest-side`, `40px`) is ignored, and it reaches to the farthest corner. Colour stops are positioned in per cent, or by angle in a `conic-gradient`, and not in lengths. The edge between two sectors of a `conic-gradient` is not smoothed. Repeating gradients are not supported.
34. `text-shadow` and `box-shadow` are not animatable: a transition or keyframes on them leave the value as the cascade has it.
35. An element with `position: fixed` inside a box with `overflow` other than `visible` scrolls with that box and is clipped by it. Put it directly into `<body>` to keep it in place.
36. A flex item does not shrink below its content, as in a browser, but there are three differences. One with a `flex-basis` (`flex: 1`) or a width in per cent does, as if it had `min-width: 0`, so `flex: 1` always means equal shares. A box with `overflow` other than `visible` counts as empty wherever it is inside the item, so text with an ellipsis can shrink without `min-width: 0` on every box around it. And in a column an item with a `height` of its own can get lower than its content.
37. A word that is wider than its box is broken, as with `overflow-wrap: anywhere`, when the box has a width; a box that takes its width from its content is at least as wide as its longest word. `overflow-wrap` and `word-break` are not supported.
38. Elements are nested 512 levels deep at most: what is deeper in the HTML becomes a sibling at that level. What scripts nest more than 1024 levels deep is not displayed. Either logs a warning. A tree, on the page or not, has at most 10,000 levels: `appendChild` and its relatives throw a `HierarchyRequestError` for a node that would be deeper, and `innerHTML` leaves it out, with a warning. A browser has no limit for scripts.
39. `backdrop-filter` works on what the page itself has painted behind the element. The game is drawn by Unity, under the finished page, so `blur()` does not frost it: over an empty part of the page the filter has nothing to work on. Whatever changes behind such an element repaints all of it, so keep a large `blur()` away from things that move all the time, above all with the CPU renderer (Direct3D 11): there `blur(8px)` on 300×200 px took about 16 ms a frame.
40. `mask` takes one layer, and of a list the first. Its alpha counts, never its luminance, and `mask-mode`, `mask-clip`, `mask-origin` and `mask-composite` are not supported: the mask is laid out in the border box and cuts off what is outside of it, shadows included. SVG is not supported, so there is no `url(#id)` in `mask`, `filter` or `clip-path`. A mask whose image is missing hides the element, as in a browser.
41. `clip-path` is measured by the border box only. Elliptical corners in `inset(… round a / b)` use the first radii, with a warning.
42. The background of `<html>` or `<body>` that fills the view (see 10) stays as it is when these elements have a `filter`, a `mask` or a `clip-path`. An inline element without a box of its own, such as a `<span>`, takes none of the effects, as with `opacity`: give it `display: inline-block`.
43. `ResizeObserver` knows horizontal writing only: `inlineSize` is the width, `blockSize` the height, and each list of sizes has one entry. The sizes are those of layout, which puts boxes on whole device pixels. `contentRect` is a plain frozen object, like the rectangles of `getBoundingClientRect`. When callbacks keep resizing what they observe, or something above it, the rest waits for the next frame as in a browser, but there is no `error` event on `window`: the log gets a warning, once per page. An observer that observes something lives on without a reference from the page and keeps the elements it observes, also once they are out of the document, so call `disconnect` when the component that made it goes away.
44. The URLs of a page start at the UI root: the document `UI/Menu/index.html` has the URL `file:///UI/Menu/index.html`, a path from the root (`/img/a.png`) names a file of the UI root, and so does `file:///img/a.png`. No file outside the root is read, and no file of another host: `file://server/...`, a drive letter, `..` past the root and a link or a junction that leads out of it are refused. With such a link in `fonts/` none of the fonts in that folder are read, and the log names the link. In Chrome, with a dev server, a path from the root starts at the root of the server, so a path relative to the file that names it is the one that means the same in both. `getComputedStyle` gives a `url()` of a style sheet file as the `file:///` URL it points to, as a browser does, but one of a `<style>` or a `style` attribute as it was written.
45. `:focus-visible` matches as browsers guess it: after a key other than a modifier, before any input, in a text field, when the game moves the focus with `SetFocus` (`xgu_view_set_focus`), and after a step with `navigate` or `xgu_view_navigate`, but not after a press of the pointer; a script that focuses follows the last input. There is no focus ring of the engine's own, where a browser draws one for `:focus-visible`: a game UI draws its own, so style `:focus-visible`. The `focusVisible` option of `focus()` is not supported.
46. `::before` and `::after` are boxes, not nodes. Layout and paint take them for the first and the last child of their element, and they inherit from it, but no script finds them: they are not in `childNodes`, `textContent` or `querySelector`, and an event over one goes to the element, as in a browser. `getComputedStyle(element, '::before')` reads the style of one, and a `transitionend` or `animationend` it ran says which in `pseudoElement`. An element without children of its own in the layout, `<input>`, `<textarea>` and `<img>`, shows no `::before` or `::after`, as in a browser.
47. A media query knows the size of the view and its pixel ratio, and nothing about the player: `hover` is `hover`, `pointer` is `fine`, `prefers-color-scheme` is `light`, `prefers-reduced-motion`, `prefers-contrast` and `prefers-reduced-transparency` are `no-preference`, `color` is 8, `color-gamut` is `srgb`, and `forced-colors` and `inverted-colors` are `none`. A game played with a gamepad or on a touch screen, or with a setting for less motion, says so with a class on `<html>`. A feature the engine does not know (`display-mode`, `device-width`) matches nothing, and so does a query it cannot parse; both are logged. `@font-face` inside `@media` counts whatever the media. A `MediaQueryList` is no node: it is an `instanceof EventTarget`, but it keeps its listeners itself, and its `change` comes before the listeners of the page get the `resize` of the window.
48. Grid has no `subgrid`, no masonry and no `grid` shorthand: write `grid-template` and `grid-auto-flow`. A line is given by a number, a name or an area, and `span` takes a number: `span header` and `2 header` (the second line of that name) are not supported, and the declaration is left out with a warning. A negative line beyond the start of the grid is its first line, where a browser adds implicit tracks before it. `baseline` aligns an item as `start` does. An absolutely positioned child of a grid is not a grid item, as in a browser, but it is placed in the padding box of the grid even when it names grid lines, where a browser places it in the area of those lines. `grid-template-columns` and `grid-template-rows` are not animatable: a transition changes them at once, and keyframes leave them as the cascade has them, with a warning. `getComputedStyle` gives `stretch` for the initial `align-items` and `align-content`, where a browser gives `normal`; in a grid both mean the same.
49. `localStorage` is one for the whole game, not one for each origin: every page of every view reads and writes the same entries, as the pages of one site do. It is kept in the file of `HtmlViewManager.LocalStorageFile` (`xgu_set_local_storage_file`), `localStorage.bin` under `Application.persistentDataPath` by default, and read once, when the file is set, or later when it cannot be read then (another program has it open): until that the storage is empty and not saved; without a file it lasts until the process ends. The file is written at most once a second after a change, and when the views are destroyed, so a crash loses the last second. The quota is 5,000,000 UTF-16 code units of keys and values together, for `localStorage` and for each `sessionStorage`; a `setItem` over it throws an `Error` named `QuotaExceededError` (there is no `DOMException`) and leaves the old value. The `storage` event goes to the windows of the other views, with the URL of the page that made the change, or an empty one when the game cleared it. `sessionStorage` is the view's own: it lasts across the reloads of the view, is gone with the view, never goes to disk and fires no event.
50. `<canvas>` has only the `2d` context: `getContext` with another type returns `null` and logs a warning once. The attributes given with `'2d'` are ignored, and `getContextAttributes()` always says `alpha: true`, `colorSpace: "srgb"`, `desynchronized: false` and `willReadFrequently: false`. The CPU draws into the bitmap, on the thread of the page, and the next frame shows a copy of it; a canvas nobody draws into costs no frame. A bitmap of more than 16384 pixels on a side, or of more than 8192 × 8192 pixels in all, is not made: the canvas stays empty, with a warning. `getTransform()` returns a plain object with `a` to `f`, `m11`, `m12`, `m21`, `m22`, `m41`, `m42`, `is2D` and `isIdentity`, not a `DOMMatrix`, and `setTransform` takes such an object with either set of names. A shadow and its shape are composited onto the bitmap together, where a browser composites the shadow first and the shape after it; with the default `source-over` the picture is the same. A negative radius in `arc`, `arcTo` or `ellipse` and an offset outside 0 to 1 in `addColorStop` throw an `Error` named `IndexSizeError`, and a colour that is no colour there one named `SyntaxError` (there is no `DOMException`). `new Path2D()` with SVG path data that has an error makes an empty path and logs a warning, where a browser keeps what comes before the error. `drawImage` and `createPattern` take an `<img>` or a `<canvas>`, not an `ImageBitmap`, a `<video>` or an SVG picture. An `<img>` whose `src` is a `unity:` texture draws nothing and logs a warning once: the canvas is drawn by the CPU, and the texture is on the GPU. `imageSmoothingQuality` `low` samples between four pixels, `medium` averages through mipmaps when the picture is drawn smaller, and `high` does too, or uses a cubic filter when it is drawn larger. A part of a picture, `drawImage` with nine arguments, is never averaged through mipmaps, so that it takes nothing from its neighbours on a sprite sheet. `measureText` returns a plain object with the members of `TextMetrics`, `emHeightAscent` and `emHeightDescent` among them, not a `TextMetrics`. Its numbers are those of Chromium on Windows: the ascent and descent of the font in whole pixels, the hanging baseline at 80% of the ascent, and the bounds of the glyphs with the outset that ClearType gives them, though the canvas draws them in grey. `font` takes what the `font` shorthand takes (see 52), and `direction` `inherit` is `ltr`, because the engine has no `direction` in CSS. `getImageData` and `putImageData` read and write the bitmap at once, with no copy from a GPU. An `ImageData` of more than 8192 × 8192 pixels throws a `RangeError`, because a canvas has no more. `toDataURL` encodes with Skia: the bytes differ from a browser's, and so do the pixels of a JPEG or WebP a little, while a PNG holds the same pixels.
51. A frame is shown when all of its pictures are decoded, where a browser shows the page without them first. A page that is being opened appears then, and its timers and animations start then. One that is already on the screen keeps its last frame until a picture that is new to it is there. Other views go on meanwhile. A script that needs the picture itself waits for it: `naturalWidth`, `naturalHeight` and the `width` and `height` of an `<img>` that is not shown have it at once, right after `src` is set, where a browser gives 0 until the picture has arrived. `decode()` does not wait: its promise is settled at the start of the first frame that has the picture. `load` and `error` still come later, as in a browser: at the start of the first frame that has the picture, and for what was asked for while the page loaded, before the `load` of the window. `complete` is false until then. Two changes of `src` in one script fire one event, for the `src` there is when it comes. A `unity:` name always fires `load`, whether or not the game has set that texture yet, because the picture shows when it does.
52. A generic family, `serif`, `sans-serif` or `monospace`, is the default font of the engine, Segoe UI, in CSS and on a canvas, where a browser on Windows has Times New Roman, Arial and Consolas. Name the font you want, as `"Segoe UI"`, `Arial` or a font of your own. The `font` shorthand takes a style, a weight, a size, a line height and the families: a declaration with `small-caps` or a `font-stretch` keyword in it is dropped, and on a canvas such a value is ignored.
53. The `error` event names a script as the log does: `js/app.js` for a file, and `page.html (inline)` for a script in the page, with the lines counted from the start of that script, where a browser gives the URL and the line of the page. The game can cause one too, with a script it runs through `ExecuteJS`. An error in a handler of `error`, and a rejection in a handler of `unhandledrejection`, is logged and makes no event. After 100 `error` events in one frame the errors that follow are only logged, so that a handler that fails again in a microtask does not hold up the game. The warning of a `ResizeObserver` that changes what it observes is not an `error` event.
54. `:disabled` and `:enabled` go by the attribute of the control itself: a `<fieldset disabled>` disables nothing inside it. `:read-write` matches the text fields and text areas the user can edit, and nothing else, because there is no `contenteditable`; `:read-only` matches every other element, as in a browser.
55. An element with an `id` is not a global variable of that name. For `<button id="play">` a bare `play` is a `ReferenceError` and `window.play` is `undefined`, where a browser gives the element. Take it with `document.getElementById('play')`.
56. `window.navigate(dir)` is there, and no browser has it: it takes one step of the draft [CSS Spatial Navigation](https://drafts.csswg.org/css-nav-1/), whose rules the engine follows with these differences. The game takes the same step with `xgu_view_navigate`. The arrow keys never do it by themselves. `navbeforefocus` is the only event of a step, there is no `navnotarget`: it comes once, before anything happens, at the element with the focus or at `body`, and its `relatedTarget` is the element found, or `null` when something would scroll or there is nothing in that direction. An element is found only where the pointer could reach it, so nothing behind an open window is, and nothing with `pointer-events: none`; one with a negative `tabindex` is not found either. A container scrolls by half of its size, and an element that comes into view within that distance gets the focus at once. Without a focus the step goes to the first element in sight, whatever the direction. After the view has lost the keyboard, to another view for example, it goes back to the element that had the focus, and after the focused element was removed, hidden or disabled it starts where that was. Radio buttons get the focus and are not checked by it. The CSS properties `spatial-navigation-action`, `spatial-navigation-contain` and `spatial-navigation-function`, and the methods `spatialNavigationSearch`, `focusableAreas` and `getSpatialNavigationContainer`, are not supported.
