// Types for unity-mock.js. Reference it next to xploit-game-ui.d.ts in the
// part of a web project that runs in a browser.

/** Plays the game for a page that runs in a browser; see unity-mock.js. */
interface XploitUnityMock {
    /** Logs every `Unity.emit` and `Unity.call` of the page to the console. True by default. */
    log: boolean;

    /** Does what `view.Send(name, ...args)` does in C#. Resolves when the handlers have run. */
    send(name: string, ...args: unknown[]): Promise<void>;

    /** Does what `view.On(name, ...)` does in C#: `handler` gets the arguments of `Unity.emit`. */
    on(name: string, handler: (...args: any[]) => void): XploitUnityMock;

    /** Removes one handler of `on`, or all of them for the event when none is given. */
    off(name: string, handler?: (...args: any[]) => void): XploitUnityMock;

    /**
     * Does what `view.RegisterFunction(name, ...)` does in C#: `Unity.call(name, ...args)`
     * resolves with what `fn` returns, or awaits it when it is a promise, and rejects
     * when it throws.
     */
    handle(name: string, fn: (...args: any[]) => unknown): XploitUnityMock;

    /** Forgets every handler and function, on both sides. */
    reset(): void;
}

/** Defined by unity-mock.js in a browser; undefined in the game. */
declare var UnityMock: XploitUnityMock | undefined;
