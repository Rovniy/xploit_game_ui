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
}

declare var Unity: XploitUnity;
