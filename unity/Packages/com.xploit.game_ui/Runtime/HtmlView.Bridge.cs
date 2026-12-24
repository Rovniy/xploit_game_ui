using System;
using System.Collections.Generic;
using System.Threading.Tasks;
using UnityEngine;

namespace Xploit.GameUI
{
    // Messages between the game and the page: Send and On, and the functions that the
    // page calls.
    public sealed partial class HtmlView
    {
        // Largest payload the runtime takes in one message (QueueBridge::kMaxPayloadBytes).
        const int MaxPayloadBytes = 4 * 1024 * 1024;

        // The arrays are replaced, never changed, so that a handler may call On or
        // Off while its event is being delivered, without a copy for every event.
        readonly Dictionary<string, WebSubscription[]> m_eventHandlers = new Dictionary<string, WebSubscription[]>();
        readonly Dictionary<string, Func<WebArguments, object>> m_functions =
            new Dictionary<string, Func<WebArguments, object>>();
        readonly Dictionary<string, Func<WebArguments, Task<object>>> m_asyncFunctions =
            new Dictionary<string, Func<WebArguments, Task<object>>>();

        // ---- to the page ---------------------------------------------------

        /// <summary>
        /// Sends an event to the page: every handler registered with
        /// Unity.on(eventName, ...) runs with these arguments. Values are
        /// serialised as JSON, so primitives, strings, arrays, dictionaries and
        /// [Serializable] types all cross. One call carries up to 4 MB of JSON.
        /// An array is one argument, except for an object[], which is the whole
        /// list of arguments.
        /// </summary>
        public void Send(string eventName, params object[] args)
        {
            if (!CanSend(eventName))
            {
                return;
            }
            if (args == null || args.Length == 0)
            {
                SendJson(eventName, null, 0);
                return;
            }
            using var json = WebJsonWriter.Rent();
            if (args.GetType() != typeof(object[]))
            {
                // A string[] is a value, not the argument list.
                json.Append('[');
                json.WriteValue<object>(args);
                json.Append(']');
            }
            else
            {
                WebJson.WriteArguments(json, args);
            }
            SendJson(eventName, json);
        }

        /// <summary>
        /// The same with one argument. The compiler picks this one and the two below by
        /// itself: a number then reaches the page without an object made for it.
        /// </summary>
        public void Send<T>(string eventName, T argument)
        {
            if (!CanSend(eventName))
            {
                return;
            }
            using var json = WebJsonWriter.Rent();
            json.Append('[');
            json.WriteValue(argument);
            json.Append(']');
            SendJson(eventName, json);
        }

        /// <summary>The same with two arguments.</summary>
        public void Send<T1, T2>(string eventName, T1 first, T2 second)
        {
            if (!CanSend(eventName))
            {
                return;
            }
            using var json = WebJsonWriter.Rent();
            json.Append('[');
            json.WriteValue(first);
            json.Append(',');
            json.WriteValue(second);
            json.Append(']');
            SendJson(eventName, json);
        }

        /// <summary>The same with three arguments.</summary>
        public void Send<T1, T2, T3>(string eventName, T1 first, T2 second, T3 third)
        {
            if (!CanSend(eventName))
            {
                return;
            }
            using var json = WebJsonWriter.Rent();
            json.Append('[');
            json.WriteValue(first);
            json.Append(',');
            json.WriteValue(second);
            json.Append(',');
            json.WriteValue(third);
            json.Append(']');
            SendJson(eventName, json);
        }

        bool CanSend(string eventName)
        {
            if (!IsCreated)
            {
                Debug.LogWarning($"[xploit_game_ui] Send on a view that is not created (\"{name}\")");
                return false;
            }
            if (string.IsNullOrEmpty(eventName))
            {
                Debug.LogError("[xploit_game_ui] Send: the event name is empty");
                return false;
            }
            return true;
        }

        void SendJson(string eventName, WebJsonWriter arguments)
        {
            var json = arguments.ToUtf8(out var length);
            SendJson(eventName, json, length);
        }

        void SendJson(string eventName, byte[] json, int length)
        {
            if (length > MaxPayloadBytes)
            {
                Debug.LogError($"[xploit_game_ui] Send(\"{eventName}\"): {DescribeTooLarge(length)}; nothing was sent", this);
                return;
            }
            var status = Native.xgu_view_send_event(m_handle, eventName, json);
            if (status != Native.Status.Ok)
            {
                Debug.LogError($"[xploit_game_ui] Send(\"{eventName}\") failed: {status}");
            }
        }

        static string DescribeTooLarge(int bytes)
        {
            return $"{bytes / (1024f * 1024f):0.0} MB of JSON is more than the " +
                   $"{MaxPayloadBytes / (1024 * 1024)} MB one message can carry";
        }

        // ---- from the page -------------------------------------------------

        /// <summary>
        /// Subscribes to Unity.emit(eventName, ...) from page script. Dispose what it returns
        /// to end the subscription, or call <see cref="Off"/>; a handler that lives as long
        /// as the view needs neither.
        /// </summary>
        public IDisposable On(string eventName, Action<WebEvent> callback)
        {
            var subscription = new WebSubscription(this, eventName, callback);
            if (string.IsNullOrEmpty(eventName) || callback == null)
            {
                subscription.End();
                return subscription;
            }
            if (!m_eventHandlers.TryGetValue(eventName, out var handlers))
            {
                handlers = Array.Empty<WebSubscription>();
            }
            var longer = new WebSubscription[handlers.Length + 1];
            handlers.CopyTo(longer, 0);
            longer[handlers.Length] = subscription;
            m_eventHandlers[eventName] = longer;
            return subscription;
        }

        /// <summary>
        /// Removes one handler, or every handler for the event when
        /// <paramref name="callback"/> is null.
        /// </summary>
        public void Off(string eventName, Action<WebEvent> callback = null)
        {
            if (string.IsNullOrEmpty(eventName) || !m_eventHandlers.TryGetValue(eventName, out var handlers))
            {
                return;
            }
            foreach (var handler in handlers)
            {
                if (callback == null)
                {
                    handler.End();
                }
                else if (handler.Callback == callback)
                {
                    Remove(handler);
                    return;
                }
            }
            if (callback == null)
            {
                m_eventHandlers.Remove(eventName);
            }
        }

        internal void Remove(WebSubscription subscription)
        {
            subscription.End();
            var handlers = m_eventHandlers[subscription.EventName];
            if (handlers.Length == 1)
            {
                m_eventHandlers.Remove(subscription.EventName);
                return;
            }
            m_eventHandlers[subscription.EventName] = Array.FindAll(handlers, handler => handler != subscription);
        }

        /// <summary>
        /// Registers a function the page can await through Unity.call(name, ...).
        /// The handler runs on Unity's main thread; whatever it returns becomes
        /// the resolved value, and an exception rejects the page's promise.
        /// A handler that returns a Task goes to RegisterFunctionAsync.
        /// </summary>
        public void RegisterFunction(string name, Func<WebArguments, object> callback)
        {
            if (string.IsNullOrEmpty(name) || callback == null)
            {
                return;
            }
            // A lambda shows what it returns only when it is called, see DispatchCall.
            if (IsAwaitable(callback.Method.ReturnType))
            {
                Debug.LogError($"[xploit_game_ui] RegisterFunction(\"{name}\"): {DescribeAwaitable(callback.Method.ReturnType)}",
                    this);
                return;
            }
            m_asyncFunctions.Remove(name);
            m_functions[name] = callback;
        }

        /// <summary>
        /// Same as <see cref="RegisterFunction"/> for work that takes more than a
        /// frame. The page's promise settles when the task does.
        /// </summary>
        public void RegisterFunctionAsync(string name, Func<WebArguments, Task<object>> callback)
        {
            if (string.IsNullOrEmpty(name) || callback == null)
            {
                return;
            }
            m_functions.Remove(name);
            m_asyncFunctions[name] = callback;
        }

        /// <summary>
        /// The same for a handler that returns a Task of any type. One that returns
        /// Unity's Awaitable is taken by <see cref="HtmlViewAwaitableExtensions"/>.
        /// </summary>
        public void RegisterFunctionAsync<T>(string name, Func<WebArguments, Task<T>> callback)
        {
            if (callback != null)
            {
                RegisterFunctionAsync(name, async args => (object)await callback(args));
            }
        }

        /// <summary>The same for a handler without a result: the page's promise resolves with null.</summary>
        public void RegisterFunctionAsync(string name, Func<WebArguments, Task> callback)
        {
            if (callback != null)
            {
                RegisterFunctionAsync(name, async args =>
                {
                    await callback(args);
                    return (object)null;
                });
            }
        }

        static readonly Dictionary<Type, bool> s_awaitable = new Dictionary<Type, bool>();

        // Task, ValueTask, Unity's Awaitable, and those of libraries: what C# can await.
        static bool IsAwaitable(Type type)
        {
            if (!s_awaitable.TryGetValue(type, out var awaitable))
            {
                // By type first: IL2CPP may have stripped a GetAwaiter that nothing calls.
                var kind = type.IsGenericType ? type.GetGenericTypeDefinition() : type;
                awaitable = typeof(Task).IsAssignableFrom(type) || kind == typeof(ValueTask) || kind == typeof(ValueTask<>) ||
                            kind == typeof(Awaitable) || kind == typeof(Awaitable<>) ||
                            type.GetMethod("GetAwaiter", Type.EmptyTypes) != null;
                s_awaitable.Add(type, awaitable);
            }
            return awaitable;
        }

        static string DescribeAwaitable(Type type)
        {
            var typeName = typeof(Task).IsAssignableFrom(type) ? "Task" : type.Name.Split('`')[0];
            return $"the handler returns {(typeName[0] == 'A' ? "an" : "a")} {typeName}, which the page cannot wait for. " +
                   "Register it with RegisterFunctionAsync.";
        }

        public void UnregisterFunction(string name)
        {
            if (string.IsNullOrEmpty(name))
            {
                return;
            }
            m_functions.Remove(name);
            m_asyncFunctions.Remove(name);
        }

        /// <summary>
        /// Delivers what the page queued. Called once a frame by
        /// <see cref="HtmlViewManager"/>, on the main thread.
        /// </summary>
        internal void PumpMessages()
        {
            if (!IsCreated)
            {
                return;
            }
            var message = new Native.Message
            {
                StructSize = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.Message>(),
            };
            // A handler may call Send or even Load, so the loop re-reads the
            // handle state every time. Bounded, because the page answers on a thread
            // of its own and may do so faster than the handlers run.
            const int maxPerFrame = 1024;
            for (int i = 0; i < maxPerFrame && IsCreated && Native.xgu_view_poll_message(m_handle, ref message); i++)
            {
                var name = Utf8Text.Name(message.Name);
                switch (message.Kind)
                {
                    case Native.MessageKind.Emit:
                        DispatchEmit(name, message.Json);
                        break;
                    case Native.MessageKind.Call:
                        DispatchCall(message.Id, name, WebArguments.FromJson(Utf8Text.Decode(message.Json)));
                        break;
                    case Native.MessageKind.NavigateOut:
                        DispatchNavigatedOut(name);
                        break;
                    case Native.MessageKind.ClipboardWrite:
                        GUIUtility.systemCopyBuffer = WebArguments.FromJson(Utf8Text.Decode(message.Json)).GetString(0);
                        break;
                    case Native.MessageKind.ClipboardRead:
                        AnswerClipboardRead(message.Id);
                        break;
                }
            }
        }

        void DispatchEmit(string eventName, IntPtr json)
        {
            if (!m_eventHandlers.TryGetValue(eventName, out var handlers))
            {
                if (EnableDebug)
                {
                    Debug.Log($"[xploit_game_ui] no handler for Unity.emit(\"{eventName}\")");
                }
                return;
            }
            var webEvent = new WebEvent(eventName, WebArguments.FromJson(Utf8Text.Decode(json)), this);
            foreach (var handler in handlers)
            {
                try
                {
                    handler.Callback?.Invoke(webEvent); // null when one before it ended it
                }
                catch (Exception error)
                {
                    // One bad handler must not stop the others or the frame.
                    Debug.LogException(error, this);
                }
            }
        }

        void DispatchCall(ulong id, string functionName, WebArguments args)
        {
            var handle = m_handle;
            if (m_functions.TryGetValue(functionName, out var sync))
            {
                try
                {
                    var result = sync(args);
                    if (result != null && IsAwaitable(result.GetType()))
                    {
                        var reason = DescribeAwaitable(result.GetType());
                        Debug.LogError($"[xploit_game_ui] Unity.call(\"{functionName}\"): {reason}", this);
                        Reject(handle, id, functionName, "TypeError", reason);
                        return;
                    }
                    Reply(handle, id, functionName, true, result);
                }
                catch (Exception error)
                {
                    Reject(handle, id, functionName, error);
                    Debug.LogException(error, this);
                }
                return;
            }
            if (m_asyncFunctions.TryGetValue(functionName, out var async))
            {
                RunAsyncCall(handle, id, functionName, async, args);
                return;
            }
            Reject(handle, id, functionName, "ReferenceError", $"no C# function is registered as \"{functionName}\"");
        }

        /// <summary>
        /// Whether the page may ask what is in the clipboard at any time, with
        /// <c>navigator.clipboard.readText()</c>, for a Paste button for example. Off, as the
        /// player may have copied a password elsewhere: the promise is rejected with a
        /// NotAllowedError then. Ctrl+V needs no permission, and neither does
        /// <c>writeText()</c>.
        /// </summary>
        public bool AllowClipboardRead { get; set; }

        void AnswerClipboardRead(ulong id)
        {
            const string function = "navigator.clipboard.readText";
            if (AllowClipboardRead)
            {
                Reply(m_handle, id, function, true, GUIUtility.systemCopyBuffer);
                return;
            }
            Reject(m_handle, id, function, "NotAllowedError",
                "the game does not let this page read the clipboard; HtmlView.AllowClipboardRead does");
        }

        async void RunAsyncCall(ulong handle, ulong id, string functionName, Func<WebArguments, Task<object>> handler,
            WebArguments args)
        {
            try
            {
                var result = await handler(args);
                Reply(handle, id, functionName, true, result);
            }
            catch (Exception error)
            {
                Reject(handle, id, functionName, error);
                Debug.LogError($"[xploit_game_ui] Unity.call(\"{functionName}\") failed: {error}", this);
            }
        }

        void Reply(ulong handle, ulong id, string functionName, bool ok, object value)
        {
            if (!IsCreated || m_handle != handle)
            {
                return; // the view that asked went away while the call was running
            }
            using var writer = WebJsonWriter.Rent();
            writer.WriteValue(value);
            var json = writer.ToUtf8(out var length);
            if (length > MaxPayloadBytes)
            {
                // The page is waiting, so it has to hear about it as well.
                var reason = DescribeTooLarge(length);
                Debug.LogError($"[xploit_game_ui] Unity.call(\"{functionName}\"): {reason}; the call is rejected", this);
                Reject(handle, id, functionName, "RangeError", reason);
                return;
            }
            var status = Native.xgu_view_reply(m_handle, id, ok, json);
            if (status != Native.Status.Ok && EnableDebug)
            {
                Debug.LogWarning($"[xploit_game_ui] the answer to Unity.call(\"{functionName}\") was not delivered: {status}",
                    this);
            }
        }

        void Reject(ulong handle, ulong id, string functionName, Exception error)
        {
            Reply(handle, id, functionName, false, new Dictionary<string, object>
            {
                { "name", error.GetType().Name },
                { "message", error.Message },
                { "stack", error.StackTrace ?? string.Empty },
            });
        }

        void Reject(ulong handle, ulong id, string functionName, string errorName, string message)
        {
            Reply(handle, id, functionName, false, new Dictionary<string, object>
            {
                { "name", errorName },
                { "message", message },
            });
        }
    }
}
