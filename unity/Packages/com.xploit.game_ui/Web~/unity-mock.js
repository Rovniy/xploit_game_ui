// A stand-in for the `Unity` object of xploit_game_ui, for working on a page in a
// browser. Load it before the scripts of the page:
//
//   <script src="unity-mock.js"></script>
//
// In the game the real bridge is there already, and this script leaves it alone.
// In a browser it defines `Unity` for the page and `UnityMock` for the developer,
// who plays the game from the console or from a script of their own:
//
//   UnityMock.send('health', 75);                      // view.Send("health", 75)
//   UnityMock.on('inventory', () => console.log('!'));  // view.On("inventory", ...)
//   UnityMock.handle('getAmmo', () => 30);              // view.RegisterFunction("getAmmo", ...)
//   UnityMock.setState('gold', 120);                    // view.SetState("gold", 120)
//
// It behaves as the bridge does where a page could tell the difference: the values
// travel as JSON, every message arrives later and not during the call that sent it,
// and the errors have the names and the messages of the real ones.
(function (global) {
    'use strict';

    if (global.Unity) {
        return; // in the game, or loaded already
    }

    const pageHandlers = new Map(); // Unity.on
    const gameHandlers = new Map(); // UnityMock.on
    const functions = new Map(); // UnityMock.handle
    const state = new Map(); // key -> {json, value, version}; a removed key keeps its version
    const watchers = new Map(); // key -> [{handler, seen}]
    const changed = new Set(); // keys whose watchers have not been told yet
    let version = 0;

    // What crosses the bridge is JSON text. A cyclic structure throws here, as it does there.
    const cross = (values) => JSON.parse(JSON.stringify(values));
    const later = (work) => setTimeout(work, 0);

    function add(handlers, name, handler) {
        const key = String(name);
        if (!handlers.has(key)) {
            handlers.set(key, []);
        }
        handlers.get(key).push(handler);
    }

    function remove(handlers, name, handler) {
        const key = String(name);
        const list = handlers.get(key);
        if (!list) {
            return;
        }
        if (typeof handler !== 'function') {
            handlers.delete(key);
            return;
        }
        const index = list.indexOf(handler);
        if (index >= 0) {
            list.splice(index, 1);
        }
        if (list.length === 0) {
            handlers.delete(key);
        }
    }

    function run(handlers, name, values) {
        // A copy: a handler may add or remove handlers while it runs. Each gets values of
        // its own, as in the engine.
        for (const handler of [...(handlers.get(String(name)) || [])]) {
            try {
                handler.apply(global, cross(values));
            } catch (error) {
                console.error(error);
            }
        }
    }

    // Every reader gets the same value, so none may change it under the others.
    function freeze(value) {
        if (value && typeof value === 'object') {
            for (const key of Object.keys(value)) {
                freeze(value[key]);
            }
            Object.freeze(value);
        }
        return value;
    }

    const valueOf = (key) => {
        const entry = state.get(key);
        return entry && entry.present ? entry.value : undefined;
    };
    const versionOf = (key) => (state.has(key) ? state.get(key).version : 0);

    function changeState(key, present, json) {
        const old = state.get(key);
        if (present ? old && old.present && old.json === json : !old || !old.present) {
            return; // what was there already
        }
        state.set(key, { present, json, value: present ? freeze(JSON.parse(json)) : undefined, version: ++version });
        if (changed.size === 0) {
            later(tellWatchers); // the next frame of the engine
        }
        changed.add(key);
    }

    function tellWatchers() {
        const keys = [...changed].sort((a, b) => versionOf(a) - versionOf(b));
        changed.clear();
        for (const key of keys) {
            const current = versionOf(key);
            const due = (watchers.get(key) || []).filter((watcher) => watcher.seen < current);
            for (const watcher of due) {
                if (!(watchers.get(key) || []).includes(watcher)) {
                    continue; // stopped by a watcher before it
                }
                watcher.seen = current;
                runWatcher(watcher.handler, valueOf(key));
            }
        }
    }

    function runWatcher(handler, value) {
        try {
            handler.call(global, value);
        } catch (error) {
            console.error(error);
        }
    }

    const readOnly = (message) => () => {
        throw new TypeError(message);
    };
    const stateObject = new Proxy(Object.create(null), {
        get: (target, key) => (typeof key === 'string' ? valueOf(key) : undefined),
        has: (target, key) => typeof key === 'string' && valueOf(key) !== undefined,
        ownKeys: () => [...state.keys()].filter((key) => state.get(key).present).sort(),
        getOwnPropertyDescriptor: (target, key) =>
            typeof key === 'string' && valueOf(key) !== undefined
                ? { value: valueOf(key), writable: false, enumerable: true, configurable: true }
                : undefined,
        set: readOnly('Unity.state is read-only: the game sets it with SetState'),
        defineProperty: readOnly('Unity.state is read-only: the game sets it with SetState'),
        deleteProperty: readOnly('Unity.state is read-only: the game removes a key with RemoveState'),
    });

    function failure(name, message) {
        const error = new Error(message);
        error.name = name;
        return error;
    }

    const mock = {
        log: true,

        send(name, ...args) {
            const values = cross(args);
            return new Promise((resolve) => later(() => {
                run(pageHandlers, name, values);
                resolve();
            }));
        },

        on(name, handler) {
            if (typeof handler !== 'function') {
                throw new TypeError('UnityMock.on needs an event name and a function');
            }
            add(gameHandlers, name, handler);
            return mock;
        },

        off(name, handler) {
            remove(gameHandlers, name, handler);
            return mock;
        },

        handle(name, fn) {
            if (typeof fn !== 'function') {
                throw new TypeError('UnityMock.handle needs a function name and a function');
            }
            functions.set(String(name), fn);
            return mock;
        },

        setState(key, value) {
            changeState(String(key), true, JSON.stringify(value === undefined ? null : value));
            return mock;
        },

        removeState(key) {
            changeState(String(key), false, undefined);
            return mock;
        },

        reset() {
            pageHandlers.clear();
            gameHandlers.clear();
            functions.clear();
            watchers.clear();
            for (const key of [...state.keys()]) {
                changeState(key, false, undefined);
            }
        },
    };

    const unity = {
        emit(name, ...args) {
            if (arguments.length < 1) {
                throw new TypeError('Unity.emit needs an event name');
            }
            const values = cross(args);
            if (mock.log) {
                console.log('[Unity.emit]', String(name), ...values);
            }
            later(() => run(gameHandlers, name, values));
        },

        on(name, handler) {
            if (arguments.length < 2 || typeof handler !== 'function') {
                throw new TypeError('Unity.on needs an event name and a function');
            }
            add(pageHandlers, name, handler);
        },

        off(name, handler) {
            if (arguments.length < 1) {
                throw new TypeError('Unity.off needs an event name');
            }
            remove(pageHandlers, name, handler);
        },

        call(name, ...args) {
            if (arguments.length < 1) {
                throw new TypeError('Unity.call needs a function name');
            }
            let values;
            try {
                values = cross(args);
            } catch {
                return Promise.reject(new TypeError('arguments are not JSON-serialisable'));
            }
            const key = String(name);
            if (mock.log) {
                console.log('[Unity.call]', key, ...values);
            }
            return new Promise((resolve, reject) => later(async () => {
                const fn = functions.get(key);
                if (!fn) {
                    reject(failure('ReferenceError', 'no C# function is registered as "' + key + '"'));
                    return;
                }
                try {
                    // C# answers null for nothing, and the answer is JSON too.
                    resolve(cross([await fn.apply(global, values)])[0]);
                } catch (error) {
                    reject(failure(error && error.name ? error.name : 'Error', error && error.message !== undefined ? error.message : String(error)));
                }
            }));
        },
    };
    Object.defineProperty(unity, 'state', { value: stateObject, enumerable: true });
    unity.watch = function watch(key, handler) {
        if (arguments.length < 2 || typeof handler !== 'function') {
            throw new TypeError('Unity.watch needs a key and a function');
        }
        const name = String(key);
        const watcher = { handler, seen: versionOf(name) };
        if (!watchers.has(name)) {
            watchers.set(name, []);
        }
        watchers.get(name).push(watcher);
        runWatcher(handler, valueOf(name)); // the value there is now
        return function stop() {
            const list = watchers.get(name);
            if (list && list.includes(watcher)) {
                list.splice(list.indexOf(watcher), 1);
            }
        };
    };
    Object.defineProperty(unity, 'isMock', { value: true });

    global.Unity = unity;
    global.UnityMock = mock;
})(typeof globalThis !== 'undefined' ? globalThis : window);
