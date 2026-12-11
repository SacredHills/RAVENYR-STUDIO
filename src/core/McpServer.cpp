#include "McpServer.h"
#include <juce_events/juce_events.h>

namespace ff
{
namespace
{
juce::var makeObject (std::initializer_list<std::pair<const char*, juce::var>> kv)
{
    auto* o = new juce::DynamicObject();
    for (auto& p : kv) o->setProperty (p.first, p.second);
    return juce::var (o);
}
juce::var textContent (const juce::String& text) { juce::Array<juce::var> a; a.add (makeObject ({ { "type", "text" }, { "text", text } })); return a; }
}

McpServer::McpServer (juce::String n, juce::String v, juce::String i)
    : juce::Thread ("MCP server"), name (std::move (n)), version (std::move (v)), instructions (std::move (i)) {}

McpServer::~McpServer() { stop(); }

void McpServer::addTool (Tool t) { const juce::ScopedLock sl (toolLock); tools.push_back (std::move (t)); }

juce::var McpServer::callTool (const juce::String& toolName, const juce::var& arguments)
{
    std::function<juce::var (const juce::var&)> fn;
    {
        const juce::ScopedLock sl (toolLock);
        for (auto& t : tools) if (t.name == toolName) fn = t.run;
    }
    if (! fn) throw std::runtime_error (("No tool called " + toolName).toStdString());
    return fn (arguments);
}

bool McpServer::start (int port)
{
    stop();
    auto l = std::make_unique<juce::StreamingSocket>();
    if (! l->createListener (port, "127.0.0.1")) return false;
    listener = std::move (l);
    listenPort = port;
    running = true;
    startThread();
    return true;
}

void McpServer::stop()
{
    running = false;
    if (listener != nullptr) listener->close();   // wakes the accept loop
    stopThread (3000);
    listener.reset();
}

void McpServer::onMessageThread (std::function<void()> fn)
{
    if (juce::MessageManager::getInstance()->isThisTheMessageThread()) { fn(); return; }
    struct Ctx { std::function<void()>* fn; std::exception_ptr error; } ctx { &fn, nullptr };
    juce::MessageManager::getInstance()->callFunctionOnMessageThread ([] (void* p) -> void* {
        auto& c = *static_cast<Ctx*> (p);
        try { (*c.fn)(); } catch (...) { c.error = std::current_exception(); }
        return nullptr;
    }, &ctx);
    if (ctx.error) std::rethrow_exception (ctx.error);
}

juce::var McpServer::prop (const char* type, const juce::String& description) { return makeObject ({ { "type", type }, { "description", description } }); }
juce::var McpServer::arrayOf (const char* itemType, const juce::String& description)
{
    return makeObject ({ { "type", "array" }, { "items", makeObject ({ { "type", itemType } }) }, { "description", description } });
}
juce::var McpServer::schema (const juce::StringArray& required, std::initializer_list<std::pair<const char*, juce::var>> properties)
{
    auto* props = new juce::DynamicObject();
    for (auto& p : properties) props->setProperty (p.first, p.second);
    juce::Array<juce::var> req;
    for (auto& r : required) req.add (r);
    return makeObject ({ { "type", "object" }, { "properties", juce::var (props) }, { "required", req } });
}

// ------------------------------------------------------------------ protocol

juce::var McpServer::handleRequest (const juce::var& req, bool& isNotification)
{
    const auto method = req["method"].toString();
    const auto id = req["id"];
    isNotification = ! req.hasProperty ("id");
    auto result = [&] (juce::var r) { return makeObject ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", r } }); };
    auto error = [&] (int code, const juce::String& msg) {
        return makeObject ({ { "jsonrpc", "2.0" }, { "id", id }, { "error", makeObject ({ { "code", code }, { "message", msg } }) } });
    };

    if (method == "initialize")
    {
        const auto asked = req["params"]["protocolVersion"].toString();
        return result (makeObject ({ { "protocolVersion", asked.isNotEmpty() ? asked : "2025-03-26" },
                                     { "capabilities", makeObject ({ { "tools", makeObject ({ { "listChanged", false } }) } }) },
                                     { "serverInfo", makeObject ({ { "name", name }, { "version", version } }) },
                                     { "instructions", instructions } }));
    }
    if (method == "ping") return result (makeObject ({}));
    if (method == "tools/list")
    {
        juce::Array<juce::var> list;
        const juce::ScopedLock sl (toolLock);
        for (auto& t : tools)
        {
            list.add (makeObject ({ { "name", t.name }, { "description", t.description }, { "inputSchema", t.inputSchema },
                                    { "annotations", makeObject ({ { "readOnlyHint", t.readOnly } }) } }));
        }
        return result (makeObject ({ { "tools", list } }));
    }
    if (method == "tools/call")
    {
        const auto toolName = req["params"]["name"].toString();
        auto args = req["params"]["arguments"];
        if (! args.isObject()) args = makeObject ({});
        std::function<juce::var (const juce::var&)> fn;
        {
            const juce::ScopedLock sl (toolLock);
            for (auto& t : tools) if (t.name == toolName) fn = t.run;
        }
        if (! fn) return error (-32602, "Unknown tool: " + toolName);
        try
        {
            const auto value = fn (args);
            const auto text = value.isString() ? value.toString() : juce::JSON::toString (value, false);
            return result (makeObject ({ { "content", textContent (text) }, { "isError", false } }));
        }
        catch (const std::exception& e)
        {
            return result (makeObject ({ { "content", textContent (juce::String (e.what())) }, { "isError", true } }));
        }
    }
    if (isNotification) return {};   // notifications/initialized, cancelled, ...
    return error (-32601, "Method not found: " + method);
}

juce::String McpServer::handleMessage (const juce::String& body)
{
    const auto parsed = juce::JSON::parse (body);
    if (parsed.isVoid())
        return juce::JSON::toString (makeObject ({ { "jsonrpc", "2.0" }, { "id", juce::var() }, { "error", makeObject ({ { "code", -32700 }, { "message", "Parse error" } }) } }), true);
    if (auto* batch = parsed.getArray())
    {
        juce::Array<juce::var> replies;
        for (auto& r : *batch)
        {
            bool note = false;
            auto reply = handleRequest (r, note);
            if (! note) replies.add (reply);
        }
        return replies.isEmpty() ? juce::String() : juce::JSON::toString (juce::var (replies), true);
    }
    bool note = false;
    auto reply = handleRequest (parsed, note);
    return note ? juce::String() : juce::JSON::toString (reply, true);
}

// ------------------------------------------------------------------ HTTP

void McpServer::run()
{
    while (running.load() && ! threadShouldExit())
    {
        std::unique_ptr<juce::StreamingSocket> c (listener->waitForNextConnection());
        if (c == nullptr) { if (! running.load()) break; juce::Thread::sleep (20); continue; }
        serve (*c);
        c->close();
    }
}

void McpServer::serve (juce::StreamingSocket& s)
{
    // read the request head
    juce::String head;
    juce::MemoryBlock rest;
    char buf[4096];
    const juce::int64 deadline = juce::Time::getMillisecondCounter() + 15000;
    int headEnd = -1;
    while (headEnd < 0)
    {
        if (juce::Time::getMillisecondCounter() > (juce::uint32) deadline || head.length() > 65536) return;
        if (s.waitUntilReady (true, 500) <= 0) continue;
        const int n = s.read (buf, sizeof (buf), false);
        if (n <= 0) return;
        rest.append (buf, (size_t) n);
        const auto text = juce::String::fromUTF8 ((const char*) rest.getData(), (int) rest.getSize());
        headEnd = text.indexOf ("\r\n\r\n");
        if (headEnd >= 0) head = text.substring (0, headEnd);
    }
    const auto firstLine = head.upToFirstOccurrenceOf ("\r\n", false, false);
    const auto verb = firstLine.upToFirstOccurrenceOf (" ", false, false);
    auto header = [&] (const juce::String& key) {
        for (auto& line : juce::StringArray::fromLines (head.fromFirstOccurrenceOf ("\r\n", false, false)))
            if (line.upToFirstOccurrenceOf (":", false, false).trim().equalsIgnoreCase (key)) return line.fromFirstOccurrenceOf (":", false, false).trim();
        return juce::String();
    };
    auto reply = [&] (int code, const juce::String& status, const juce::String& type, const juce::String& body) {
        const auto utf8 = body.toRawUTF8();
        juce::String out = "HTTP/1.1 " + juce::String (code) + " " + status + "\r\nContent-Type: " + type
                           + "\r\nContent-Length: " + juce::String ((int) std::strlen (utf8)) + "\r\nConnection: close\r\n\r\n";
        s.write (out.toRawUTF8(), (int) std::strlen (out.toRawUTF8()));
        if (body.isNotEmpty()) s.write (utf8, (int) std::strlen (utf8));
    };

    // a web page must not be able to drive the app (DNS rebinding / cross-site posts): only local hosts and no foreign Origin
    auto isLocal = [] (const juce::String& h) {
        const auto noScheme = h.contains ("://") ? h.fromFirstOccurrenceOf ("://", false, false) : h;   // an Origin has a scheme, a Host does not
        const auto host = noScheme.upToFirstOccurrenceOf ("/", false, false).upToFirstOccurrenceOf (":", false, false);
        return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
    };
    if (! isLocal (header ("Host")) || (header ("Origin").isNotEmpty() && ! isLocal (header ("Origin"))))
        return reply (403, "Forbidden", "text/plain", "Forbidden");
    if (verb != "POST") return reply (405, "Method Not Allowed", "text/plain", "Use POST");

    const int contentLength = header ("Content-Length").getIntValue();
    if (contentLength <= 0 || contentLength > 8 * 1024 * 1024) return reply (400, "Bad Request", "text/plain", "Bad length");
    juce::MemoryBlock body;
    body.append ((const char*) rest.getData() + headEnd + 4, rest.getSize() - (size_t) (headEnd + 4));
    while ((int) body.getSize() < contentLength)
    {
        if (juce::Time::getMillisecondCounter() > (juce::uint32) deadline) return;
        if (s.waitUntilReady (true, 500) <= 0) continue;
        const int n = s.read (buf, sizeof (buf), false);
        if (n <= 0) return;
        body.append (buf, (size_t) n);
    }
    const auto response = handleMessage (juce::String::fromUTF8 ((const char*) body.getData(), contentLength));
    if (response.isEmpty()) return reply (202, "Accepted", "text/plain", {});
    reply (200, "OK", "application/json", response);
}
}
