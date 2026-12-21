// StorageEvent, and the `storage` event that a page gets when another view
// changes localStorage, as other tabs of a site do in a browser. The engine runs
// this before the first script of every page; the frames of the view call the
// function it registers for what changed elsewhere.
(function (global) {
    'use strict';

    const register = global.__xguStorage;
    delete global.__xguStorage;
    if (typeof register !== 'function') {
        return;
    }

    const textOrNull = (value) => (value === undefined || value === null ? null : String(value));

    class StorageEvent extends Event {
        #key;
        #oldValue;
        #newValue;
        #url;
        #storageArea;

        constructor(type, init) {
            if (arguments.length < 1) {
                throw new TypeError("Failed to construct 'StorageEvent': 1 argument required, but only 0 present.");
            }
            super(type, init);
            this.#key = textOrNull(init && init.key);
            this.#oldValue = textOrNull(init && init.oldValue);
            this.#newValue = textOrNull(init && init.newValue);
            this.#url = init && init.url !== undefined ? String(init.url) : '';
            this.#storageArea = (init && init.storageArea) || null;
        }

        get key() { return this.#key; }
        get oldValue() { return this.#oldValue; }
        get newValue() { return this.#newValue; }
        get url() { return this.#url; }
        get storageArea() { return this.#storageArea; }
    }

    Object.defineProperty(StorageEvent.prototype, Symbol.toStringTag, { value: 'StorageEvent', configurable: true });
    Object.defineProperty(global, 'StorageEvent', {
        value: StorageEvent, writable: true, configurable: true, enumerable: false,
    });

    register((key, oldValue, newValue, url) => {
        global.dispatchEvent(new StorageEvent('storage', {
            key, oldValue, newValue, url, storageArea: global.localStorage,
        }));
    });
})(globalThis);
