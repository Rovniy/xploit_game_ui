// window.matchMedia, MediaQueryList and MediaQueryListEvent, for the pages of
// xploit_game_ui. The engine runs this before the first script of every page.
// The engine answers the queries; this keeps the lists and tells their
// listeners when an answer changes, which only a resize of the view can do.
(function (global) {
    'use strict';

    const evaluate = global.__xguMedia;
    delete global.__xguMedia;
    if (typeof evaluate !== 'function') {
        return;
    }

    const illegal = Symbol('illegal');
    // The lists that have a listener, asked again on every resize.
    const watched = new Set();
    let checkAll = () => {};

    const flagsOf = (options) => ({
        capture: typeof options === 'boolean' ? options : Boolean(options && options.capture),
        once: typeof options === 'object' && options !== null && Boolean(options.once),
    });

    // An exception in a listener is reported and the other listeners still run,
    // as in a browser.
    const report = (error) => console.error('Uncaught ' + (error && error.stack ? error.stack : String(error)));

    class MediaQueryListEvent extends Event {
        #media;
        #matches;

        constructor(type, init) {
            if (arguments.length < 1) {
                throw new TypeError("Failed to construct 'MediaQueryListEvent': 1 argument required, but only 0 present.");
            }
            super(type, init);
            this.#media = init && init.media !== undefined ? String(init.media) : '';
            this.#matches = Boolean(init && init.matches);
        }

        get media() { return this.#media; }
        get matches() { return this.#matches; }
    }

    class MediaQueryList {
        #media;
        #matches;
        #listeners = [];
        #onchange = null;

        constructor(key, media, matches) {
            if (key !== illegal) {
                throw new TypeError('Illegal constructor');
            }
            this.#media = media;
            this.#matches = matches;
        }

        get media() { return this.#media; }
        get matches() { return evaluate(this.#media, false)[0]; }

        get onchange() { return this.#onchange; }
        set onchange(handler) {
            const next = typeof handler === 'function' || (typeof handler === 'object' && handler !== null) ? handler : null;
            // A handler takes the place in the order of its first listener, as in a browser.
            if (next && !this.#onchange) {
                this.#add({ type: 'change', handler: true, capture: false, once: false });
            } else if (!next && this.#onchange) {
                const index = this.#listeners.findIndex((entry) => entry.handler);
                if (index >= 0) {
                    this.#listeners[index].removed = true;
                    this.#listeners.splice(index, 1);
                }
                this.#watch();
            }
            this.#onchange = next;
        }

        addListener(listener) { this.addEventListener('change', listener); }
        removeListener(listener) { this.removeEventListener('change', listener); }

        addEventListener(type, listener, options) {
            if (listener === null || listener === undefined) {
                return;
            }
            const { capture, once } = flagsOf(options);
            type = String(type);
            if (this.#find(type, listener, capture) < 0) {
                this.#add({ type, listener, capture, once });
            }
        }

        removeEventListener(type, listener, options) {
            const index = this.#find(String(type), listener, flagsOf(options).capture);
            if (index >= 0) {
                this.#listeners[index].removed = true;
                this.#listeners.splice(index, 1);
                this.#watch();
            }
        }

        dispatchEvent(event) {
            if (!(event instanceof Event)) {
                throw new TypeError("Failed to execute 'dispatchEvent' on 'EventTarget': parameter 1 is not of type 'Event'.");
            }
            let stopped = false;
            const stop = event.stopImmediatePropagation;
            Object.defineProperty(event, 'target', { value: this, configurable: true });
            Object.defineProperty(event, 'currentTarget', { value: this, configurable: true });
            Object.defineProperty(event, 'stopImmediatePropagation', {
                value() { stopped = true; stop.call(event); },
                configurable: true,
            });
            for (const entry of this.#listeners.slice()) {
                if (stopped) {
                    break;
                }
                if (entry.removed || entry.type !== event.type) {
                    continue;
                }
                if (entry.once) {
                    this.removeEventListener(entry.type, entry.listener, entry.capture);
                }
                const callback = entry.handler ? this.#onchange : entry.listener;
                try {
                    if (typeof callback === 'function') {
                        callback.call(this, event);
                    } else if (callback && typeof callback.handleEvent === 'function') {
                        callback.handleEvent(event);
                    }
                } catch (error) {
                    report(error);
                }
            }
            Object.defineProperty(event, 'currentTarget', { value: null, configurable: true });
            delete event.stopImmediatePropagation;
            return !event.defaultPrevented;
        }

        #find(type, listener, capture) {
            return this.#listeners.findIndex((entry) =>
                !entry.handler && entry.type === type && entry.listener === listener && entry.capture === capture);
        }

        #add(entry) {
            this.#listeners.push(entry);
            this.#watch();
        }

        #watch() {
            if (this.#listeners.length === 0) {
                watched.delete(this);
            } else if (!watched.has(this)) {
                // What it matched while nobody listened does not count.
                this.#matches = evaluate(this.#media, false)[0];
                watched.add(this);
            }
        }

        #update() {
            const matches = evaluate(this.#media, false)[0];
            if (matches !== this.#matches) {
                this.#matches = matches;
                this.dispatchEvent(new MediaQueryListEvent('change', { media: this.#media, matches }));
            }
        }

        static {
            checkAll = () => {
                for (const list of Array.from(watched)) {
                    list.#update();
                }
            };
        }
    }

    if (typeof EventTarget === 'function') {
        Object.setPrototypeOf(MediaQueryList.prototype, EventTarget.prototype);
    }
    Object.defineProperty(MediaQueryList.prototype, Symbol.toStringTag, { value: 'MediaQueryList', configurable: true });
    Object.defineProperty(MediaQueryListEvent.prototype, Symbol.toStringTag, { value: 'MediaQueryListEvent', configurable: true });

    function matchMedia(query) {
        if (arguments.length < 1) {
            throw new TypeError("Failed to execute 'matchMedia' on 'Window': 1 argument required, but only 0 present.");
        }
        const [matches, media] = evaluate(String(query), true);
        return new MediaQueryList(illegal, media, matches);
    }

    const define = (name, value) =>
        Object.defineProperty(global, name, { value, writable: true, configurable: true, enumerable: false });
    define('matchMedia', matchMedia);
    define('MediaQueryList', MediaQueryList);
    define('MediaQueryListEvent', MediaQueryListEvent);
    // The view resizes, or its pixel ratio changes: nothing else changes an answer.
    global.addEventListener('resize', () => checkAll());
})(globalThis);
