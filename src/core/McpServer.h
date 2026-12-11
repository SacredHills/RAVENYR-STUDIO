#pragma once
#include <juce_core/juce_core.h>
#include <functional>
#include <vector>

namespace ff
{
/** A small Model Context Protocol server: lets an AI assistant (Claude, say) use the app through tools. It speaks JSON-RPC over HTTP
    ("streamable HTTP", one POST per message) on 127.0.0.1 only, so it is reachable from this computer and nowhere else.

    Tool handlers run on the server's own thread; a handler that touches the project must hop to the message thread itself
    (McpServer::onMessageThread). A handler returns a JSON value (shown to the assistant as text) or throws std::runtime_error
    (shown as a tool error the assistant can read and react to). */
class McpServer : private juce::Thread
{
public:
    struct Tool
    {
        juce::String name, description;
        juce::var inputSchema;   // JSON Schema object
        std::function<juce::var (const juce::var& arguments)> run;
        bool readOnly = false;
    };

    McpServer (juce::String serverName, juce::String serverVersion, juce::String instructions);
    ~McpServer() override;

    void addTool (Tool);
    /** Starts listening; false if the port is taken. */
    bool start (int port);
    void stop();
    bool isRunning() const { return running.load(); }
    int port() const { return listenPort; }

    /** Handles one JSON-RPC request body; returns the response body, or an empty string for a notification. (The HTTP side calls this;
        public so tests can drive the protocol without a socket.) */
    juce::String handleMessage (const juce::String& body);

    /** Runs one tool by name, the way an assistant's call would (the app's own panels use this so that they and the assistant do exactly the same
        thing). Call it from a background thread, not the message thread: a tool may wait for the message thread. Throws std::runtime_error
        with the tool's message when the tool refuses or the name is unknown. */
    juce::var callTool (const juce::String& toolName, const juce::var& arguments);

    /** Runs `fn` on the app's message thread and waits for it (any exception it throws comes back to the caller). */
    static void onMessageThread (std::function<void()> fn);

    // schema helpers
    static juce::var schema (const juce::StringArray& required, std::initializer_list<std::pair<const char*, juce::var>> properties);
    static juce::var prop (const char* type, const juce::String& description);
    static juce::var arrayOf (const char* itemType, const juce::String& description);

private:
    void run() override;
    void serve (juce::StreamingSocket&);
    juce::var handleRequest (const juce::var& request, bool& isNotification);

    juce::String name, version, instructions;
    std::vector<Tool> tools;
    juce::CriticalSection toolLock;
    std::unique_ptr<juce::StreamingSocket> listener;
    std::atomic<bool> running { false };
    int listenPort = 0;
};
}
