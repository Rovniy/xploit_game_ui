// Types for the pages of xploit_game_ui.
//
// Copy this file into the web project and name it in the "include" of
// tsconfig.json, or reference it from a file that needs it:
//
//   /// <reference path="./xploit-game-ui.d.ts" />
//
// It describes what the engine puts into every page; the DOM itself is typed by
// TypeScript's own lib.dom. What the engine leaves out of the DOM is listed in
// docs/css-support.md.

/**
 * The values the game gives the page with `SetState`, by key. Empty here: declare
 * the keys a page uses, and `Unity.state` and `Unity.watch` know their types.
 *
 *   interface XploitUnityState { gold: number; player: { name: string; level: number } }
 *
 * In a module (a file with `import` or `export`), put it in `declare global { }`.
 */
interface XploitUnityState {}

/** A key that `XploitUnityState` does not declare, so that a declared one gets its own type. */
type OtherStateKey<K extends string> = K extends keyof XploitUnityState ? never : K;

/** The bridge to the game, which xploit_game_ui puts into every page as `Unity`. */
interface XploitUnity {
    /**
     * Tells the game that something happened: `view.On(name, e => ...)` in C#
     * gets the arguments. They travel as JSON, so `undefined` and functions in
     * them become `null`, and a cyclic object throws.
     */
    emit(name: string, ...args: unknown[]): void;

    /** Runs `handler` with the arguments of every `view.Send(name, ...)` from C#. */
    on(name: string, handler: (...args: any[]) => void): void;

    /** Removes one handler, or all the handlers of the event when none is given. */
    off(name: string, handler?: (...args: any[]) => void): void;

    /**
     * Calls the C# function registered as `name` with `view.RegisterFunction` or
     * `RegisterFunctionAsync`, and resolves with what it returns. It rejects with
     * an `Error` whose `name` is the type of the C# exception, also when no
     * function has that name (`ReferenceError`), and with a `TypeError` when the
     * arguments cannot be written as JSON.
     */
    call<T = unknown>(name: string, ...args: unknown[]): Promise<T>;

    /**
     * What the game set with `view.SetState(key, value)` or
     * `HtmlViewManager.SetState(key, value)`; a key it has not set is missing.
     * It is there from the first script of the page on. A value is frozen, and
     * stays the same object until the game sets the key again. Writing to the
     * state throws a `TypeError`.
     */
    readonly state: Readonly<Partial<XploitUnityState>> & { readonly [key: string]: unknown };

    /**
     * Runs `handler` with `Unity.state[key]` now, and then in the next frame
     * after each change: once however often the game changed it in between, and
     * before the animation frames of that frame. The value is `undefined` while
     * the key is not set. Returns the function that stops the watching.
     */
    watch<K extends keyof XploitUnityState>(key: K, handler: (value: XploitUnityState[K] | undefined) => void): () => void;
    watch<T = unknown, K extends string = string>(key: OtherStateKey<K>, handler: (value: T | undefined) => void): () => void;
}

declare var Unity: XploitUnity;

type SpatialNavigationDirection = 'up' | 'down' | 'left' | 'right';

/**
 * Moves the focus to the next button or field in a direction, or scrolls what is
 * around it. No browser has it, so a page that also runs in Chrome calls
 * `window.navigate?.(dir)`.
 */
declare function navigate(dir: SpatialNavigationDirection): void;

/**
 * `navbeforefocus`: the focus is about to move in a direction. `relatedTarget` is the
 * element it goes to, or `null` when something scrolls or nothing is there.
 * `preventDefault()` keeps it where it is.
 */
interface NavigationEvent extends Event {
    readonly dir: SpatialNavigationDirection;
    readonly relatedTarget: Element | null;
}

interface GlobalEventHandlersEventMap {
    navbeforefocus: NavigationEvent;
}
