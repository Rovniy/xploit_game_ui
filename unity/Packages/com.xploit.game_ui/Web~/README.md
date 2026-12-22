# For the web project

What a page made for xploit_game_ui can use outside of Unity. Copy the files into
the web project, by hand or with *Window ▸ Xploit ▸ Copy Page Types and Browser Mock*.

| File | What it is |
|---|---|
| `xploit-game-ui.d.ts` | TypeScript types of the `Unity` object: `emit`, `on`, `off`, `call<T>`, `state`, `watch`; and of `navigate()` with its event `navbeforefocus` |
| `unity-mock.js` | a stand-in for `Unity` in a browser, with `UnityMock` to play the game from the console |
| `unity-mock.d.ts` | the types of `UnityMock` |

`unity-mock.js` does nothing in the game, where the real bridge is there, so it is safe
to leave in the page. In a browser:

```js
UnityMock.send('health', 75);                      // as view.Send("health", 75)
UnityMock.on('inventory', () => console.log('!'));  // as view.On("inventory", ...)
UnityMock.handle('getAmmo', () => 30);              // as view.RegisterFunction("getAmmo", ...)
UnityMock.setState('gold', 120);                    // as view.SetState("gold", 120)
UnityMock.log = false;                              // stop logging what the page emits and calls
```

`UnityMock.off`, `removeState` and `reset` take handlers and values back. The mock has no
`navigate`: a page that runs in a browser too writes `window.navigate?.(direction)`.

The values travel as JSON and every message arrives later, as with the bridge, and the
errors of `Unity.call` have the same names and messages.
