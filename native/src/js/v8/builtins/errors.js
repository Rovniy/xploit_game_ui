// ErrorEvent and PromiseRejectionEvent, for the `error`, `unhandledrejection` and
// `rejectionhandled` events of the window. The engine runs this before the first
// script of every page, and calls what it registers when nobody caught an error.
(function (global) {
    'use strict';

    const register = global.__xguErrors;
    delete global.__xguErrors;
    if (typeof register !== 'function') {
        return;
    }

    const textOf = (value) => (value === undefined ? '' : `${value}`);
    let handlerArguments = () => null;

    class ErrorEvent extends Event {
        #message;
        #filename;
        #lineno;
        #colno;
        #error;

        constructor(type, init) {
            if (arguments.length < 1) {
                throw new TypeError("Failed to construct 'ErrorEvent': 1 argument required, but only 0 present.");
            }
            super(type, init);
            const given = init ?? {};
            this.#message = textOf(given.message);
            this.#filename = textOf(given.filename);
            this.#lineno = given.lineno >>> 0;
            this.#colno = given.colno >>> 0;
            this.#error = given.error;
        }

        get message() { return this.#message; }
        get filename() { return this.#filename; }
        get lineno() { return this.#lineno; }
        get colno() { return this.#colno; }
        get error() { return this.#error; }

        static {
            // What window.onerror is called with. An `error` event that is not an
            // ErrorEvent, which only a page makes, gives it the event.
            handlerArguments = (event) => (#message in event
                ? [event.#message, event.#filename, event.#lineno, event.#colno, event.#error]
                : null);
        }
    }

    class PromiseRejectionEvent extends Event {
        #promise;
        #reason;

        constructor(type, init) {
            if (arguments.length < 2) {
                throw new TypeError("Failed to construct 'PromiseRejectionEvent': 2 arguments required, but only " +
                    `${arguments.length} present.`);
            }
            if (init?.promise === undefined) {
                throw new TypeError("Failed to construct 'PromiseRejectionEvent': required member promise is undefined.");
            }
            super(type, init);
            this.#promise = init.promise;
            this.#reason = init.reason;
        }

        get promise() { return this.#promise; }
        get reason() { return this.#reason; }
    }

    for (const type of [ErrorEvent, PromiseRejectionEvent]) {
        Object.defineProperty(type.prototype, Symbol.toStringTag, { value: type.name, configurable: true });
        Object.defineProperty(global, type.name, {
            value: type, writable: true, configurable: true, enumerable: false,
        });
    }

    register(
        (message, filename, lineno, colno, error) =>
            new ErrorEvent('error', { cancelable: true, message, filename, lineno, colno, error }),
        (type, promise, reason) =>
            new PromiseRejectionEvent(type, { cancelable: type === 'unhandledrejection', promise, reason }),
        handlerArguments,
    );
})(globalThis);
