// Assistant: a language model operates a scene through tools (quench_assistant on quench_net, docs/assistant.md). A
// small workshop: a lamp, a table that takes a few objects, the time of day; six tools in MCP's shape read and
// change them. The chat pane sends the player's text through assistant::Assistant and shows what the API reports
// each frame: the text as it streams, every tool call with its arguments and its result or error, the turn's state
// and counters. Two providers: Scripted (the default, and the only one in automated runs), where a stand-in in this
// file answers through net::FakeNetwork with streamed chat completions in a provider's shape, so the engine's
// request, stream parser, tool calls, schema check and rounds all run and nothing leaves the device; and Live, an
// OpenAI-compatible provider asked with the player's own key, which lives in this process's memory only.

#include "Demo.h"

#include <quench/assistant/Assistant.h>
#include <quench/core/Json.h>
#include <quench/core/Log.h>
#include <quench/net/FakeNetwork.h>
#include <quench/net/Http.h>

#include <glm/trigonometric.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace demo {
namespace {

using namespace quench;
using namespace quench::render;

// ---------------------------------------------------------------------------------------------------- the workshop

struct NamedColor {
    const char* name;
    glm::vec3 color;
};

constexpr int kPlaces = 8; // on the table: a front row of four, then a back row
constexpr std::array<const char*, 4> kShapes{"cube", "ball", "ring", "cylinder"};
constexpr std::array<NamedColor, 7> kColors{{{"red", {0.80f, 0.08f, 0.06f}},
                                             {"orange", {0.95f, 0.42f, 0.04f}},
                                             {"yellow", {0.95f, 0.78f, 0.08f}},
                                             {"green", {0.10f, 0.58f, 0.18f}},
                                             {"blue", {0.08f, 0.28f, 0.85f}},
                                             {"purple", {0.46f, 0.16f, 0.72f}},
                                             {"white", {0.88f, 0.88f, 0.86f}}}};
constexpr std::array<NamedColor, 6> kLampColors{{{"warm", {1.00f, 0.62f, 0.30f}},
                                                 {"white", {1.00f, 0.95f, 0.88f}},
                                                 {"cool", {0.58f, 0.76f, 1.00f}},
                                                 {"red", {1.00f, 0.12f, 0.08f}},
                                                 {"green", {0.15f, 1.00f, 0.25f}},
                                                 {"blue", {0.15f, 0.30f, 1.00f}}}};

constexpr float kTableTop = 0.94f; // m: the height objects stand on
constexpr glm::vec3 kBulb(0.0f, 1.69f, -0.38f);
// The lamp is a point light without shadows (ray-traced ones on one backend and none on another would make two
// pictures), so its reach ends just past the floor: the table does not shade its light there, and little arrives.
constexpr float kLampRange = 1.85f;
constexpr float kLampIntensity = 7.0f; // at full brightness
constexpr float kExposure = 0.6f;

// The sun of a long summer day: up at 6:30, 58 degrees high at 13:00, down at 19:30.
float sunElevation(float hour) {
    const float pi = std::numbers::pi_v<float>;
    const float day = (hour - 6.5f) / 13.0f;
    if (day >= 0.0f && day <= 1.0f) return 58.0f * std::sin(pi * day);
    const float night = (hour > 19.5f ? hour - 19.5f : hour + 4.5f) / 11.0f;
    return -22.0f * std::sin(pi * night);
}
// South (+z, behind the default camera) at 13:00, west (-x) in the evening.
float sunAzimuth(float hour) { return 180.0f + (hour - 13.0f) * 15.0f; }

std::string clockText(float hour) {
    const int minutes = int(std::lround(hour * 60.0f)) % (24 * 60);
    return std::format("{:02}:{:02}", minutes / 60, minutes % 60);
}

template <typename Names>
int indexOf(const Names& names, std::string_view name) {
    for (std::size_t i = 0; i < names.size(); ++i)
        if (name == names[i]) return int(i);
    return -1;
}
template <std::size_t N>
int indexOf(const std::array<NamedColor, N>& colors, std::string_view name) {
    for (std::size_t i = 0; i < N; ++i)
        if (name == colors[i].name) return int(i);
    return -1;
}

// "a", "b", "c" for a schema's enum.
template <typename Names, typename Get>
std::string quotedList(const Names& names, Get get) {
    std::string out;
    for (const auto& n : names) out += std::format("{}\"{}\"", out.empty() ? "" : ",", get(n));
    return out;
}

json::Value parseJson(const std::string& text) { return json::parse(text).valueOr({}); }

// ------------------------------------------------------------------------------------------- the scripted provider

// The scripted provider stands in for a language model. It reads each chat request the assistant really sent (the
// player's words, this turn's tool calls and what they returned) and answers with a streamed chat completion as a
// provider sends one: text deltas word by word, tool call deltas, a finish reason, [DONE]. The answers are rules
// in this file, not a model: six prompts it knows word for word, one fixed answer for everything else.
constexpr const char* kScriptedBase = "https://scripted.invalid/v1"; // .invalid: a name that never resolves
constexpr const char* kUnknownAnswer =
    "This is the scripted provider, not a language model: it knows only the six prompts on the buttons under the "
    "input line. For anything else, start Live on the Provider tab with your own API key.";

struct ModelCall {
    std::string name;
    std::string arguments; // JSON text
};

struct ModelReply {
    std::string text;
    std::vector<ModelCall> calls;
};

// A tool call of this turn as the request carries it, with what the tool answered.
struct ToolEcho {
    std::string id;
    std::string name;
    std::string arguments;
    std::string content;
    bool error = false;
};

struct ModelInput {
    std::string player;                        // the player's words of this turn
    std::vector<std::vector<ToolEcho>> rounds; // this turn's tool calls so far, per round
    bool tools = true;                         // false: tool_choice "none" (the turn's last round)
};

ModelInput readRequest(const json::Value& body) {
    ModelInput in;
    in.tools = body["tools"].isArray() && body["tool_choice"].stringOr("auto") != "none";
    const json::Value& messages = body["messages"];
    if (!messages.isArray()) return in;
    std::size_t user = messages.array.size();
    for (std::size_t i = 0; i < messages.array.size(); ++i)
        if (messages.array[i]["role"].stringOr("") == "user") user = i;
    if (user == messages.array.size()) return in;
    // The assistant puts the state summary before the player's words: "Game state:\n...\n\nPlayer: ...".
    in.player = messages.array[user]["content"].stringOr("");
    constexpr std::string_view kPlayer = "\n\nPlayer: ";
    if (const std::size_t at = in.player.rfind(kPlayer); at != std::string::npos)
        in.player.erase(0, at + kPlayer.size());
    for (std::size_t i = user + 1; i < messages.array.size(); ++i) {
        const json::Value& m = messages.array[i];
        const std::string role = m["role"].stringOr("");
        if (role == "assistant" && m["tool_calls"].isArray()) {
            std::vector<ToolEcho> round;
            for (const json::Value& call : m["tool_calls"].array)
                round.push_back({.id = call["id"].stringOr(""),
                                 .name = call["function"]["name"].stringOr(""),
                                 .arguments = call["function"]["arguments"].stringOr("")});
            in.rounds.push_back(std::move(round));
        } else if (role == "tool" && !in.rounds.empty()) {
            const std::string id = m["tool_call_id"].stringOr("");
            for (ToolEcho& echo : in.rounds.back()) {
                if (echo.id != id) continue;
                echo.content = m["content"].stringOr("");
                // The assistant marks an error result for the model.
                constexpr std::string_view kError = "Error: ";
                if (echo.content.starts_with(kError)) {
                    echo.content.erase(0, kError.size());
                    echo.error = true;
                }
            }
        }
    }
    return in;
}

// A tool failed where a script did not expect it: the scripted model says so instead of going on.
bool gaveUp(const ModelInput& in, ModelReply& reply) {
    if (in.rounds.empty()) return false;
    for (const ToolEcho& echo : in.rounds.back()) {
        if (!echo.error) continue;
        reply = {.text = std::format("That did not work: {}.", echo.content), .calls = {}};
        return true;
    }
    return false;
}

// What get_scene returned, in a sentence or two.
std::string describeScene(const json::Value& scene) {
    const json::Value& objects = scene["table"]["objects"];
    std::string text;
    if (!objects.isArray() || objects.array.empty()) {
        text = "The table is empty.";
    } else {
        text = std::format("{} of {} places are taken: ", objects.array.size(),
                           int(scene["table"]["places"].numberOr(0.0)));
        for (std::size_t i = 0; i < objects.array.size(); ++i) {
            const json::Value& o = objects.array[i];
            text += std::format("{}a {} {}",
                                i == 0                          ? ""
                                : i + 1 == objects.array.size() ? " and "
                                                                : ", ",
                                o["color"].stringOr("?"), o["shape"].stringOr("?"));
        }
        text += ".";
    }
    const json::Value& lamp = scene["lamp"];
    if (lamp["on"].boolOr(false))
        text += std::format(" The lamp is on ({}, {} %)", lamp["color"].stringOr("?"),
                            int(std::lround(lamp["brightness"].numberOr(0.0) * 100.0)));
    else
        text += " The lamp is off";
    text += std::format(", and it is {}.", clockText(float(scene["time"]["hour"].numberOr(0.0))));
    return text;
}

ModelReply warmLamp(const ModelInput& in) {
    if (in.rounds.empty()) return {.text = {}, .calls = {{"set_lamp", R"({"color":"warm","brightness":0.6})"}}};
    if (ModelReply no; gaveUp(in, no)) return no;
    return {.text = std::format("Done: {}.", in.rounds.back().front().content), .calls = {}};
}

// Two calls in one round.
ModelReply cubeAndBall(const ModelInput& in) {
    if (in.rounds.empty())
        return {.text = {},
                .calls = {{"add_object", R"({"shape":"cube","color":"red"})"},
                          {"add_object", R"({"shape":"ball","color":"blue"})"}}};
    if (ModelReply no; gaveUp(in, no)) return no;
    return {.text = "A red cube and a blue ball stand on the table now.", .calls = {}};
}

// Bad arguments first: the schema check refuses them before the tool runs, the error goes back to the model, and
// the next round corrects the call.
ModelReply evening(const ModelInput& in) {
    if (in.rounds.empty()) return {.text = {}, .calls = {{"set_time", R"({"hour":"evening"})"}}};
    if (in.rounds.size() == 1 && in.rounds[0].front().error)
        return {.text = "The tool takes the hour as a number: half past seven is 19.5.",
                .calls = {{"set_time", R"({"hour":19.5})"}}};
    if (ModelReply no; gaveUp(in, no)) return no;
    return {.text = std::format("Evening: {}.", in.rounds.back().front().content), .calls = {}};
}

// A read-only tool with a structured result, which the answer is written from.
ModelReply whatIsThere(const ModelInput& in) {
    if (in.rounds.empty()) return {.text = {}, .calls = {{"get_scene", "{}"}}};
    if (ModelReply no; gaveUp(in, no)) return no;
    return {.text = describeScene(parseJson(in.rounds.back().front().content)), .calls = {}};
}

// A round that depends on the one before: the id of the cube comes from get_scene's result.
ModelReply swapCube(const ModelInput& in) {
    if (in.rounds.empty()) return {.text = {}, .calls = {{"get_scene", "{}"}}};
    if (ModelReply no; gaveUp(in, no)) return no;
    if (in.rounds.size() == 1) {
        const json::Value scene = parseJson(in.rounds[0].front().content);
        for (const json::Value& o : scene["table"]["objects"].array) {
            if (o["shape"].stringOr("") != "cube") continue;
            return {.text = std::format("Object {} is a cube.", int(o["id"].numberOr(0.0))),
                    .calls = {{"remove_object", std::format(R"({{"id":{}}})", int(o["id"].numberOr(0.0)))},
                              {"add_object", R"({"shape":"ring","color":"green"})"}}};
        }
        return {.text = "There is no cube on the table, so there is nothing to swap.", .calls = {}};
    }
    return {.text = "The cube is gone, and a green ring lies in its place.", .calls = {}};
}

ModelReply clearTable(const ModelInput& in) {
    if (in.rounds.empty()) return {.text = {}, .calls = {{"clear_table", "{}"}}};
    if (ModelReply no; gaveUp(in, no)) return no;
    return {.text = std::format("Done: {}.", in.rounds.back().front().content), .calls = {}};
}

struct Script {
    const char* label;  // the button
    const char* prompt; // what it sends, and what the scripted provider knows
    ModelReply (*reply)(const ModelInput&);
};

constexpr std::array<Script, 6> kScripts{
    {{"Warm lamp", "Make the lamp warm and a little dimmer.", warmLamp},
     {"Cube and ball", "Put a red cube and a blue ball on the table.", cubeAndBall},
     {"Evening", "Make it evening.", evening},
     {"What is there?", "What is on the table?", whatIsThere},
     {"Swap the cube", "Swap the cube for a green ring.", swapCube},
     {"Clear table", "Clear the table.", clearTable}}};

// Letters and digits in lower case, single spaces: "Make it evening!" is "make it evening".
std::string normalized(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out += c;
        } else if (c >= 'A' && c <= 'Z') {
            out += char(c - 'A' + 'a');
        } else if (!out.empty() && out.back() != ' ') {
            out += ' ';
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

ModelReply scriptedAnswer(const ModelInput& in) {
    const std::string asked = normalized(in.player);
    for (const Script& script : kScripts) {
        if (asked != normalized(script.prompt)) continue;
        ModelReply reply = script.reply(in);
        if (!in.tools && !reply.calls.empty())
            return {.text = "This turn has no round left for another tool call.", .calls = {}};
        return reply;
    }
    return {.text = kUnknownAnswer, .calls = {}};
}

// One chunk of a streamed chat completion with this delta.
std::string streamEvent(json::Value delta, const char* finish = nullptr) {
    json::Value choice = json::Value::makeObject();
    choice.object["index"] = json::Value::makeNumber(0);
    choice.object["delta"] = std::move(delta);
    choice.object["finish_reason"] = finish ? json::Value::makeString(finish) : json::Value();
    json::Value chunk = json::Value::makeObject();
    chunk.object["id"] = json::Value::makeString("scripted");
    chunk.object["object"] = json::Value::makeString("chat.completion.chunk");
    chunk.object["model"] = json::Value::makeString("scripted");
    chunk.object["choices"] = json::Value::makeArray();
    chunk.object["choices"].array.push_back(std::move(choice));
    return "data: " + assistant::writeCompactJson(chunk) + "\n\n";
}

json::Value textDelta(std::string piece) {
    json::Value delta = json::Value::makeObject();
    delta.object["role"] = json::Value::makeString("assistant");
    delta.object["content"] = json::Value::makeString(std::move(piece));
    return delta;
}

// A tool call's delta: the first one names it, the following ones carry pieces of its arguments.
json::Value callDelta(int index, const std::string& id, const std::string& name, std::string arguments) {
    json::Value function = json::Value::makeObject();
    if (!name.empty()) function.object["name"] = json::Value::makeString(name);
    function.object["arguments"] = json::Value::makeString(std::move(arguments));
    json::Value call = json::Value::makeObject();
    call.object["index"] = json::Value::makeNumber(index);
    if (!id.empty()) {
        call.object["id"] = json::Value::makeString(id);
        call.object["type"] = json::Value::makeString("function");
    }
    call.object["function"] = std::move(function);
    json::Value delta = json::Value::makeObject();
    delta.object["role"] = json::Value::makeString("assistant");
    delta.object["content"] = json::Value();
    delta.object["tool_calls"] = json::Value::makeArray();
    delta.object["tool_calls"].array.push_back(std::move(call));
    return delta;
}

class ScriptedProvider {
public:
    ScriptedProvider() { setSpeed(80.0f); }

    net::FakeNetwork& network() { return m_fake; }
    static std::string chatUrl() { return std::string(kScriptedBase) + "/chat/completions"; }
    static std::string answerUrl() { return std::string(kScriptedBase) + "/scripted/answer"; }

    // Characters a second of the streamed text; the wait before an answer's first piece follows it.
    void setSpeed(float charactersPerSecond) {
        m_speed = std::clamp(charactersPerSecond, 10.0f, 5000.0f);
        // The fake fixes an answer when its request is sent, before anybody has read the request. So the chat URL
        // answers with a redirect after the model's thinking time, and the fake looks the redirect's target up when
        // it follows it: by then update() has read the request and put the answer there.
        net::FakeResponse wait = net::FakeResponse::redirect(307, answerUrl());
        wait.headerDelay = 28.0 / double(m_speed);
        m_fake.respond("POST", chatUrl(), std::move(wait));
    }
    float speed() const { return m_speed; }
    int requests() const { return m_requests; }

    // Before the assistant's update(), every frame: answers the chat requests that arrived since the last call.
    void update() {
        const std::vector<net::FakeRecord>& records = m_fake.requests();
        for (; m_seen < records.size(); ++m_seen) {
            const net::Request& request = records[m_seen].request;
            if (request.url != chatUrl()) continue; // the redirect's second leg
            ++m_requests;
            const std::string body(reinterpret_cast<const char*>(request.body.data()), request.body.size());
            m_fake.respond("POST", answerUrl(), streamed(scriptedAnswer(readRequest(parseJson(body)))));
        }
        // The fake keeps what it received; nothing in flight points into the list now.
        if (m_fake.open() == 0 && m_seen >= 32) {
            m_fake.clearRequests();
            m_seen = 0;
        }
    }

private:
    net::FakeResponse streamed(const ModelReply& reply) {
        net::FakeResponse response;
        response.status = 200;
        response.headers = {{"Content-Type", "text/event-stream"}};
        const double perCharacter = 1.0 / double(m_speed);
        for (std::size_t at = 0; at < reply.text.size();) {
            std::size_t end = reply.text.find(' ', at);
            end = end == std::string::npos ? reply.text.size() : end + 1;
            response.body.push_back(
                {perCharacter * double(end - at), streamEvent(textDelta(reply.text.substr(at, end - at)))});
            at = end;
        }
        for (std::size_t i = 0; i < reply.calls.size(); ++i) {
            const ModelCall& call = reply.calls[i];
            const std::size_t half = call.arguments.size() / 2;
            response.body.push_back({perCharacter * double(call.name.size()),
                                     streamEvent(callDelta(int(i), std::format("call_{}", ++m_calls), call.name, {}))});
            response.body.push_back(
                {perCharacter * double(half), streamEvent(callDelta(int(i), {}, {}, call.arguments.substr(0, half)))});
            response.body.push_back({perCharacter * double(call.arguments.size() - half),
                                     streamEvent(callDelta(int(i), {}, {}, call.arguments.substr(half)))});
        }
        response.body.push_back(
            {perCharacter * 4.0,
             streamEvent(textDelta({}), reply.calls.empty() ? "stop" : "tool_calls") + "data: [DONE]\n\n"});
        return response;
    }

    net::FakeNetwork m_fake;
    std::size_t m_seen = 0; // of the fake's received requests
    float m_speed = 80.0f;
    int m_requests = 0;
    int m_calls = 0;
};

// ------------------------------------------------------------------------------------------------------ the section

constexpr const char* kSystemPrompt =
    "You operate a small workshop scene in a game engine's demo through the tools you are given: a lamp over a "
    "table, objects on the table and the time of day. Use the tools to do what the player asks; read the scene "
    "with get_scene when you need ids. Answer in one or two short sentences of plain text.";

constexpr std::array<const char*, 2> kPresetNames{"OpenRouter", "OpenAI"};

constexpr ImVec4 kPlayerColor(0.55f, 0.80f, 1.00f, 1.0f);
constexpr ImVec4 kToolColor(0.72f, 0.72f, 0.78f, 1.0f);
constexpr ImVec4 kResultColor(0.60f, 0.85f, 0.62f, 1.0f);
constexpr ImVec4 kErrorColor(1.00f, 0.50f, 0.42f, 1.0f);
constexpr ImVec4 kNoteColor(0.95f, 0.80f, 0.40f, 1.0f);

void wrapped(const std::string& text) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
}

void wrapped(const ImVec4& color, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    wrapped(text);
    ImGui::PopStyleColor();
}

// Best effort: the bytes are overwritten before the string lets go of them.
void wipe(std::string& secret) {
    std::fill(secret.begin(), secret.end(), '\0');
    secret.clear();
    secret.shrink_to_fit();
}

class AssistantSection final : public Section {
public:
    AssistantSection() {
        camera.target = glm::vec3(0.0f, 0.9f, -0.75f);
        camera.distance = 4.7f;
        camera.yaw = glm::radians(18.0f);
        camera.pitch = glm::radians(14.0f);
        camera.minDistance = 2.0f;
        camera.maxDistance = 14.0f;
        settings.bloomStrength = 0.12f;
    }

    std::string_view id() const override { return "assistant"; }
    std::string_view title() const override { return "Assistant"; }
    std::string_view about() const override {
        return "A language model changes this workshop through tools: the lamp, the objects on the table, the time "
               "of day. Scripted by default, so nothing leaves the device; Live asks a real model with your own key.";
    }
    float panelWidth() const override { return 26.0f; }

    Result<void> init(Context& c) override {
        // Live cannot start in a run nobody sits at: a scenario, a capture, a timed quit.
        m_automated = c.app.scripted() || c.app.deterministic();
        for (const std::string& argument : c.app.arguments())
            if (argument == "--script" || argument == "--capture" || argument == "--quit-after") m_automated = true;
        if (!m_automated) {
            const net::Client probe;
            m_backend = probe.available();
            m_backendName = probe.backendName();
        }
        setPreset(0);

        m_scene.emplace(c.app.device());
        Scene& s = *m_scene;
        const Result<MeshId> floor = addMesh(s, planeMesh(glm::vec2(9.0f), 9.0f));
        const Result<MeshId> box = addMesh(s, boxMesh(glm::vec3(0.5f)));
        const Result<MeshId> ball = addMesh(s, sphereMesh(0.5f, 24, 48));
        const Result<MeshId> ring = addMesh(s, torusMesh(0.14f, 0.06f, 48, 20));
        const Result<MeshId> tube = addMesh(s, cylinderMesh(0.5f, 0.5f, 40));
        const Result<MeshId> disk = addMesh(s, diskMesh(0.5f, 40));
        for (const Result<MeshId>* m : {&floor, &box, &ball, &ring, &tube, &disk})
            if (!*m) return Error{m->error()};
        m_box = *box;
        m_ball = *ball;
        m_ring = *ring;
        m_tube = *tube;
        m_disk = *disk;

        s.addInstance({.mesh = *floor,
                       .material = addCheckerMaterial(c, s, glm::vec3(0.36f, 0.35f, 0.34f),
                                                      glm::vec3(0.27f, 0.265f, 0.26f), 1.0f, 0.8f)});
        const MaterialId plaster =
            s.addMaterial({.baseColor = glm::vec4(0.60f, 0.58f, 0.54f, 1.0f), .roughness = 0.9f});
        const MaterialId wood = s.addMaterial({.baseColor = glm::vec4(0.42f, 0.27f, 0.14f, 1.0f), .roughness = 0.6f});
        const MaterialId darkWood =
            s.addMaterial({.baseColor = glm::vec4(0.24f, 0.15f, 0.08f, 1.0f), .roughness = 0.7f});
        const MaterialId metal =
            s.addMaterial({.baseColor = glm::vec4(0.10f, 0.11f, 0.13f, 1.0f), .roughness = 0.45f, .doubleSided = true});
        const auto put = [&](MeshId mesh, MaterialId material, const glm::vec3& at, const glm::vec3& scale) {
            return s.addInstance({.mesh = mesh, .material = material, .transform = placed(at, scale)});
        };
        // The wall behind the table with a shelf, the table, a stool beside it.
        put(*box, plaster, {0.0f, 1.6f, -1.75f}, {7.0f, 3.2f, 0.2f});
        put(*box, darkWood, {-1.9f, 2.0f, -1.5f}, {1.6f, 0.05f, 0.3f});
        put(*box, wood, {0.0f, 0.9f, -0.7f}, {2.6f, 0.08f, 1.2f});
        for (const float x : {-1.2f, 1.2f})
            for (const float z : {-0.2f, -1.2f}) put(*box, darkWood, {x, 0.43f, z}, {0.08f, 0.86f, 0.08f});
        put(*box, darkWood, {0.0f, 0.3f, -1.2f}, {2.4f, 0.05f, 0.05f});
        put(*tube, darkWood, {2.1f, 0.3f, -0.4f}, {0.36f, 0.6f, 0.36f});
        put(*disk, wood, {2.1f, 0.6f, -0.4f}, glm::vec3(0.4f));
        // The lamp: a foot on the table, a pole, an arm, a shade over the bulb.
        put(*tube, metal, {0.0f, kTableTop + 0.015f, -1.18f}, {0.26f, 0.03f, 0.26f});
        put(*disk, metal, {0.0f, kTableTop + 0.03f, -1.18f}, glm::vec3(0.26f));
        put(*box, metal, {0.0f, 1.41f, -1.18f}, {0.03f, 0.92f, 0.03f});
        put(*box, metal, {0.0f, 1.87f, (kBulb.z - 1.18f) * 0.5f}, {0.03f, 0.03f, kBulb.z + 1.18f + 0.06f});
        put(*tube, metal, {0.0f, 1.79f, kBulb.z}, {0.36f, 0.16f, 0.36f});
        put(*disk, metal, {0.0f, 1.87f, kBulb.z}, glm::vec3(0.36f));
        m_bulbMaterial = s.addMaterial({.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1.0f), .roughness = 0.4f});
        s.addInstance({.mesh = *ball,
                       .material = m_bulbMaterial,
                       .transform = placed(kBulb, glm::vec3(0.13f)),
                       .castsShadows = false});
        m_objectMaterial = s.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.45f});

        m_sun = s.addLight({.type = LightType::Directional});
        m_lamp = s.addLight({.type = LightType::Point, .intensity = 0.0f, .castsShadows = false});
        applyLamp();
        applyTime();

        makeAssistant();
        return {};
    }

    void leave(Context& c) override {
        (void)c;
        // A turn does not go on behind another section.
        if (m_assistant && m_assistant->busy()) {
            m_assistant->cancel();
            takeEvents();
        }
    }

    void update(Context& c, double frameDt) override {
        (void)c;
        if (!m_assistant) return;
        m_clock += frameDt;
        if (!m_live) m_scripted.update();
        m_assistant->update();
        takeEvents();
        if (m_assistant->state() == assistant::State::Thinking) {
            const std::size_t size = m_assistant->partialText().size();
            if (size > m_partialSize) ++m_pieces;
            m_partialSize = size;
        }
    }

    void controls(Context& c) override {
        m_points.clear();
        if (!ImGui::BeginTabBar("##assistant")) return;
        const auto tab = [this](const char* label, int index) {
            const bool open =
                ImGui::BeginTabItem(label, nullptr, m_selectTab == index ? ImGuiTabItemFlags_SetSelected : 0);
            note(std::format("tab{}", index));
            return open;
        };
        if (tab("Chat", 0)) {
            chatTab(c);
            ImGui::EndTabItem();
        }
        if (tab("Tools", 1)) {
            toolsTab();
            ImGui::EndTabItem();
        }
        if (tab("Scene", 2)) {
            sceneTab();
            ImGui::EndTabItem();
        }
        if (tab("Provider", 3)) {
            providerTab();
            ImGui::EndTabItem();
        }
        m_selectTab = -1;
        ImGui::EndTabBar();
    }

    void stats(Context& c) override {
        (void)c;
        if (!m_assistant) return;
        const assistant::Stats& turn = m_assistant->stats();
        const assistant::Stats& all = m_assistant->totals();
        ImGui::TextWrapped("Turn: %d round%s, %d tool call%s, %d refused or failed, %.1f s", turn.rounds,
                           turn.rounds == 1 ? "" : "s", turn.toolCalls, turn.toolCalls == 1 ? "" : "s", m_turnErrors,
                           turn.totalTime);
        ImGui::TextWrapped("Session: %d answered, %d failed, %d cancelled; %d requests, %d tool calls", m_answered,
                           m_failed, m_cancelled, all.requests, all.toolCalls);
        if (all.usage.promptTokens > 0 || all.usage.completionTokens > 0)
            ImGui::TextWrapped("Tokens: %lld in, %lld out", static_cast<long long>(all.usage.promptTokens),
                               static_cast<long long>(all.usage.completionTokens));
        if (m_live)
            ImGui::TextWrapped("Provider: %s, %s (%s)", m_assistant->settings().name.c_str(),
                               m_assistant->settings().chatModel.c_str(), m_assistant->client().backendName());
        else
            ImGui::TextWrapped("Provider: scripted, %d requests answered through net::FakeNetwork",
                               m_scripted.requests());
        ImGui::TextWrapped("Scene: lamp %s (%s, %d %%), %d of %d places taken, %s", m_lampOn ? "on" : "off",
                           kLampColors[std::size_t(m_lampColor)].name, int(std::lround(m_lampBrightness * 100.0f)),
                           int(m_items.size()), kPlaces, clockText(m_hour).c_str());
    }

    Scene& scene() override { return *m_scene; }

    std::optional<double> value(std::string_view name) const override {
        if (!m_assistant) return std::nullopt;
        assistant::Assistant& a = *m_assistant;
        if (name == "assistant_state") return double(int(a.state()));
        if (name == "assistant_busy") return a.busy() ? 1.0 : 0.0;
        if (name == "assistant_rounds") return double(a.stats().rounds);
        if (name == "assistant_tool_calls") return double(a.stats().toolCalls);
        if (name == "assistant_tool_errors") return double(m_turnErrors);
        if (name == "assistant_pieces") return double(m_pieces);
        if (name == "assistant_answer_chars") return double(a.answer().size());
        if (name == "assistant_answered") return double(m_answered);
        if (name == "assistant_failed") return double(m_failed);
        if (name == "assistant_cancelled") return double(m_cancelled);
        if (name == "assistant_requests") return double(m_scripted.requests());
        if (name == "assistant_history") return double(a.historyTurns());
        if (name == "assistant_transcript") return double(m_log.size());
        if (name == "assistant_tools") return double(a.tools().size());
        if (name == "assistant_mode") return m_live ? 1.0 : 0.0;
        if (name == "assistant_live_allowed") return liveAllowed() ? 1.0 : 0.0;
        if (name == "assistant_key_set") return m_key.empty() ? 0.0 : 1.0;
        if (name == "assistant_tab") return double(m_tab);
        if (name == "lamp_on") return m_lampOn ? 1.0 : 0.0;
        if (name == "lamp_color") return double(m_lampColor);
        if (name == "lamp_brightness") return double(m_lampBrightness);
        if (name == "time_hour") return double(m_hour);
        if (name == "sun_elevation") return double(sunElevation(m_hour));
        if (name == "table_objects") return double(m_items.size());
        // table_shape0 .. 7, table_color0 .. 7: the index of the shape and colour at a place, -1 when it is free.
        for (const bool shape : {true, false}) {
            const std::string_view prefix = shape ? "table_shape" : "table_color";
            if (!name.starts_with(prefix) || name.size() != prefix.size() + 1) continue;
            const int place = name.back() - '0';
            if (place < 0 || place >= kPlaces) return std::nullopt;
            for (const Item& item : m_items)
                if (item.place == place) return double(shape ? item.shape : item.color);
            return -1.0;
        }
        return std::nullopt;
    }

    bool set(Context& c, std::string_view name, std::string_view value) override {
        (void)c;
        if (!m_assistant) return false;
        const std::optional<float> number = parseFloat(value);
        const std::optional<bool> flag = parseBool(value);
        if (name == "assistant_prompt" && number) {
            // An example prompt by its index, as its button sends it.
            const int index = int(*number);
            return index >= 0 && index < int(kScripts.size()) && ask(kScripts[std::size_t(index)].prompt);
        } else if (name == "assistant_cancel" && flag) {
            if (*flag) cancel();
        } else if (name == "assistant_new" && flag) {
            if (*flag) newChat();
        } else if (name == "assistant_tab" && number) {
            m_selectTab = std::clamp(int(*number), 0, 3);
        } else if (name == "assistant_speed" && number) {
            m_scripted.setSpeed(*number);
        } else if (name == "assistant_live" && flag) {
            // Refused without a network backend, without a key, and in every automated run.
            setLive(*flag);
        } else if (name == "lamp_on" && flag) {
            m_lampOn = *flag;
            applyLamp();
        } else if (name == "lamp_color" && number) {
            m_lampColor = std::clamp(int(*number), 0, int(kLampColors.size()) - 1);
            applyLamp();
        } else if (name == "lamp_brightness" && number) {
            m_lampBrightness = std::clamp(*number, 0.0f, 1.0f);
            applyLamp();
        } else if (name == "time_hour" && number) {
            setHour(*number);
        } else if (name == "table_clear" && flag) {
            if (*flag) clearItems();
        } else {
            return false;
        }
        return true;
    }

    // `@assistant:input`, `@assistant:send`, `@assistant:cancel`, `@assistant:new`, `@assistant:prompt0` .. 5 and
    // `@assistant:tab0` .. 3: the chat pane's items, while they are drawn.
    std::optional<glm::vec2> point(const Context& c, std::string_view name) const override {
        (void)c;
        constexpr std::string_view kPrefix = "assistant:";
        if (!name.starts_with(kPrefix)) return std::nullopt;
        name.remove_prefix(kPrefix.size());
        for (const auto& [item, at] : m_points)
            if (item == name) return at;
        return std::nullopt;
    }

    void shutdown(Context& c) override {
        (void)c;
        if (m_assistant) wipe(m_assistant->settings().apiKey);
        m_assistant.reset();
        wipe(m_key);
        m_keyInput.fill('\0');
        m_items.clear();
        m_scene.reset();
    }

private:
    struct Item {
        int id = 0;
        int shape = 0;
        int color = 0;
        int place = 0;
        std::array<InstanceId, 2> instances{};
        int instanceCount = 0;
    };

    enum class EntryKind { Player, Answer, Tool, Note, Failure };
    struct Entry {
        EntryKind kind = EntryKind::Note;
        std::string text;      // the words; a tool's result or error
        std::string name;      // a tool's name
        std::string arguments; // as the model sent them
        std::uint32_t turn = 0;
        std::size_t call = 0; // its index in the turn's tool calls
        bool finished = false;
        bool error = false;
    };

    // ------------------------------------------------------------------------------------------------ the workshop

    void applyLamp() {
        const glm::vec3 color = kLampColors[std::size_t(m_lampColor)].color;
        const float level = m_lampOn ? m_lampBrightness : 0.0f;
        m_scene->setLight(m_lamp, {.type = LightType::Point,
                                   .color = color,
                                   .intensity = kLampIntensity * level,
                                   .position = kBulb - glm::vec3(0.0f, 0.06f, 0.0f),
                                   .range = kLampRange,
                                   .castsShadows = false});
        m_scene->setMaterial(m_bulbMaterial,
                             {.baseColor = glm::vec4(glm::vec3(0.25f) + color * 0.5f, 1.0f),
                              .emissive = level > 0.0f ? color * (1.5f + 10.0f * level) : glm::vec3(0.0f),
                              .roughness = 0.4f});
    }

    void applyTime() { setDaylight(*m_scene, m_sun, sunElevation(m_hour), sunAzimuth(m_hour), kExposure); }

    void setHour(float hour) {
        m_hour = std::clamp(hour, 0.0f, 24.0f);
        if (m_hour >= 24.0f) m_hour = 0.0f;
        applyTime();
    }

    static glm::vec3 placeAt(int place) {
        // Under the lamp first, then toward the ends of the table.
        constexpr std::array<float, 4> kAcross{-0.3f, 0.3f, -0.9f, 0.9f};
        return {kAcross[std::size_t(place % 4)], kTableTop, place < 4 ? -0.55f : -0.98f};
    }

    // Puts an object at the first free place; nullptr when the table is full.
    const Item* addItem(int shape, int color) {
        std::array<bool, kPlaces> taken{};
        for (const Item& item : m_items) taken[std::size_t(item.place)] = true;
        const auto free = std::ranges::find(taken, false);
        if (free == taken.end()) return nullptr;
        Item item{.id = m_nextId++, .shape = shape, .color = color, .place = int(free - taken.begin())};
        const glm::vec3 at = placeAt(item.place);
        const glm::vec4 tint(kColors[std::size_t(color)].color, 1.0f);
        const auto put = [&](MeshId mesh, const glm::vec3& offset, const glm::vec3& scale) {
            item.instances[std::size_t(item.instanceCount++)] = m_scene->addInstance(
                {.mesh = mesh, .material = m_objectMaterial, .transform = placed(at + offset, scale), .color = tint});
        };
        switch (shape) {
        case 0: put(m_box, {0.0f, 0.17f, 0.0f}, glm::vec3(0.34f)); break;
        case 1: put(m_ball, {0.0f, 0.19f, 0.0f}, glm::vec3(0.38f)); break;
        case 2: put(m_ring, {0.0f, 0.06f, 0.0f}, glm::vec3(1.0f)); break;
        default:
            put(m_tube, {0.0f, 0.19f, 0.0f}, {0.3f, 0.38f, 0.3f});
            put(m_disk, {0.0f, 0.38f, 0.0f}, glm::vec3(0.3f));
            break;
        }
        m_items.push_back(item);
        return &m_items.back();
    }

    void removeItem(std::size_t index) {
        const Item& item = m_items[index];
        for (int i = 0; i < item.instanceCount; ++i) m_scene->removeInstance(item.instances[std::size_t(i)]);
        m_items.erase(m_items.begin() + std::ptrdiff_t(index));
    }

    int clearItems() {
        const int count = int(m_items.size());
        while (!m_items.empty()) removeItem(m_items.size() - 1);
        return count;
    }

    static std::string itemText(const Item& item) {
        return std::format("{} {}", kColors[std::size_t(item.color)].name, kShapes[std::size_t(item.shape)]);
    }

    std::string lampText() const {
        const int percent = int(std::lround(m_lampBrightness * 100.0f));
        const char* color = kLampColors[std::size_t(m_lampColor)].name;
        return m_lampOn ? std::format("the lamp is on, {}, at {} % brightness", color, percent)
                        : std::format("the lamp is off ({}, {} % when on)", color, percent);
    }

    // What get_scene returns, and each turn's state summary.
    json::Value sceneJson() const {
        json::Value lamp = json::Value::makeObject();
        lamp.object["on"] = json::Value::makeBool(m_lampOn);
        lamp.object["color"] = json::Value::makeString(kLampColors[std::size_t(m_lampColor)].name);
        lamp.object["brightness"] = json::Value::makeNumber(std::round(double(m_lampBrightness) * 100.0) / 100.0);
        json::Value time = json::Value::makeObject();
        time.object["hour"] = json::Value::makeNumber(std::round(double(m_hour) * 100.0) / 100.0);
        time.object["sun_elevation_degrees"] = json::Value::makeNumber(std::round(double(sunElevation(m_hour))));
        json::Value objects = json::Value::makeArray();
        for (const Item& item : m_items) {
            json::Value o = json::Value::makeObject();
            o.object["id"] = json::Value::makeNumber(item.id);
            o.object["shape"] = json::Value::makeString(kShapes[std::size_t(item.shape)]);
            o.object["color"] = json::Value::makeString(kColors[std::size_t(item.color)].name);
            o.object["place"] = json::Value::makeNumber(item.place + 1);
            objects.array.push_back(std::move(o));
        }
        json::Value table = json::Value::makeObject();
        table.object["places"] = json::Value::makeNumber(kPlaces);
        table.object["objects"] = std::move(objects);
        json::Value scene = json::Value::makeObject();
        scene.object["lamp"] = std::move(lamp);
        scene.object["time"] = std::move(time);
        scene.object["table"] = std::move(table);
        return scene;
    }

    // --------------------------------------------------------------------------------------------------- the tools

    void registerTools(assistant::ToolRegistry& tools) {
        using assistant::ToolResult;
        const std::string shapes = quotedList(kShapes, [](const char* name) { return name; });
        const std::string colors = quotedList(kColors, [](const NamedColor& c) { return c.name; });
        const std::string lampColors = quotedList(kLampColors, [](const NamedColor& c) { return c.name; });
        const auto add = [&tools](assistant::Tool tool) {
            if (const Result<void> added = tools.add(std::move(tool)); !added)
                log::error("demo", "assistant tool: {}", added.error());
        };

        add({.name = "get_scene",
             .description = "Read the workshop: the lamp, the time of day and the objects on the table with their "
                            "ids and places.",
             .inputSchema = parseJson(R"({"type":"object","properties":{},"additionalProperties":false})"),
             .annotations = {.title = "Read the scene", .readOnly = true},
             .handler = [this](const json::Value&) { return ToolResult::ok(sceneJson()); }});

        add({.name = "set_lamp",
             .description = "Switch the lamp over the table on or off, or change the colour or brightness of its "
                            "light. Give only what should change.",
             .inputSchema = parseJson(std::format(
                 R"({{"type":"object","properties":{{"on":{{"type":"boolean","description":"On or off."}},)"
                 R"("color":{{"type":"string","enum":[{}],"description":"The colour of the light."}},)"
                 R"("brightness":{{"type":"number","minimum":0,"maximum":1,"description":"0 is dark, 1 is full."}}}},)"
                 R"("additionalProperties":false}})",
                 lampColors)),
             .annotations = {.title = "Set the lamp", .readOnly = false, .destructive = false, .idempotent = true},
             .handler = [this](const json::Value& arguments) {
                 if (!arguments.has("on") && !arguments.has("color") && !arguments.has("brightness"))
                     return ToolResult::error("nothing to change: give on, color or brightness");
                 if (arguments.has("on")) m_lampOn = arguments["on"].boolOr(m_lampOn);
                 if (arguments.has("color"))
                     m_lampColor = std::max(indexOf(kLampColors, arguments["color"].stringOr("")), 0);
                 if (arguments.has("brightness"))
                     m_lampBrightness = float(std::clamp(arguments["brightness"].numberOr(0.0), 0.0, 1.0));
                 applyLamp();
                 return ToolResult::ok(lampText());
             }});

        add({.name = "add_object",
             .description = "Put an object on the table, at the first free place. The table has 8 places.",
             .inputSchema =
                 parseJson(std::format(R"({{"type":"object","properties":{{"shape":{{"type":"string","enum":[{}]}},)"
                                       R"("color":{{"type":"string","enum":[{}]}}}},"required":["shape","color"],)"
                                       R"("additionalProperties":false}})",
                                       shapes, colors)),
             .annotations = {.title = "Add an object", .readOnly = false, .destructive = false},
             .handler = [this](const json::Value& arguments) {
                 const int shape = indexOf(kShapes, arguments["shape"].stringOr(""));
                 const int color = indexOf(kColors, arguments["color"].stringOr(""));
                 if (shape < 0 || color < 0) return ToolResult::error("unknown shape or color");
                 const Item* item = addItem(shape, color);
                 if (!item)
                     return ToolResult::error(std::format("the table is full: all {} places are taken; remove an "
                                                          "object or clear the table first",
                                                          kPlaces));
                 return ToolResult::ok(std::format("object {}, a {}, stands at place {} ({} of {} places free)",
                                                   item->id, itemText(*item), item->place + 1,
                                                   kPlaces - int(m_items.size()), kPlaces));
             }});

        add({.name = "remove_object",
             .description = "Take one object off the table by its id (from get_scene or add_object).",
             .inputSchema =
                 parseJson(R"({"type":"object","properties":{"id":{"type":"integer","minimum":1,)"
                           R"("description":"The object's id."}},"required":["id"],"additionalProperties":false})"),
             .annotations = {.title = "Remove an object", .readOnly = false, .destructive = true},
             .handler = [this](const json::Value& arguments) {
                 const int id = int(arguments["id"].numberOr(0.0));
                 for (std::size_t i = 0; i < m_items.size(); ++i) {
                     if (m_items[i].id != id) continue;
                     const std::string what = itemText(m_items[i]);
                     removeItem(i);
                     return ToolResult::ok(std::format("object {}, the {}, is off the table", id, what));
                 }
                 std::string ids;
                 for (const Item& item : m_items) ids += std::format("{}{}", ids.empty() ? "" : ", ", item.id);
                 return ToolResult::error(ids.empty() ? std::format("no object {}: the table is empty", id)
                                                      : std::format("no object {}; the objects are: {}", id, ids));
             }});

        add({.name = "clear_table",
             .description = "Take every object off the table. This cannot be undone.",
             .inputSchema = parseJson(R"({"type":"object","properties":{},"additionalProperties":false})"),
             .annotations = {.title = "Clear the table", .readOnly = false, .destructive = true, .idempotent = true},
             .handler = [this](const json::Value&) {
                 const int count = clearItems();
                 return ToolResult::ok(count == 0 ? std::string("the table was empty already")
                                                  : std::format("the table is empty; {} object{} taken off", count,
                                                                count == 1 ? "" : "s"));
             }});

        add({.name = "set_time",
             .description = "Set the time of day; the sun and the sky follow it.",
             .inputSchema =
                 parseJson(R"({"type":"object","properties":{"hour":{"type":"number","minimum":0,"maximum":24,)"
                           R"("description":"Hours on a 24 hour clock; 13.5 is half past one."}},"required":["hour"],)"
                           R"("additionalProperties":false})"),
             .annotations = {.title = "Set the time", .readOnly = false, .destructive = false, .idempotent = true},
             .handler = [this](const json::Value& arguments) {
                 setHour(float(arguments["hour"].numberOr(double(m_hour))));
                 const int elevation = int(std::lround(sunElevation(m_hour)));
                 if (elevation == 0)
                     return ToolResult::ok(std::format("it is {}; the sun is on the horizon", clockText(m_hour)));
                 return ToolResult::ok(std::format("it is {}; the sun is {} degrees {} the horizon", clockText(m_hour),
                                                   std::abs(elevation), elevation > 0 ? "above" : "under"));
             }});

        // The list as the API presents it, for the Tools tab: what MCP's tools/list returns.
        m_toolViews.clear();
        const json::Value list = tools.list();
        m_toolListBytes = assistant::writeCompactJson(list).size();
        for (const json::Value& tool : list["tools"].array) {
            ToolView view;
            view.name = tool["name"].stringOr("");
            view.description = tool["description"].stringOr("");
            view.schema = json::write(tool["inputSchema"]);
            const json::Value& hints = tool["annotations"];
            if (hints.isObject()) view.annotations = assistant::writeCompactJson(hints);
            for (const auto& [key, label] :
                 {std::pair{"readOnlyHint", "read-only"}, std::pair{"destructiveHint", "destructive"},
                  std::pair{"idempotentHint", "idempotent"}})
                if (hints[key].boolOr(false)) view.hints += std::format("{}{}", view.hints.empty() ? "" : ", ", label);
            m_toolViews.push_back(std::move(view));
        }
    }

    // ----------------------------------------------------------------------------------------------- the assistant

    bool liveAllowed() const { return !m_automated && m_backend; }

    std::string liveBlocked() const {
        if (m_automated) return "Live cannot start in an automated run (--script, --capture, --quit-after).";
        if (!m_backend)
            return "Live is not available: this build has no network backend (quench_net has NSURLSession on Apple "
                   "platforms and fetch in a browser).";
        return {};
    }

    assistant::ProviderSettings preset() const {
        return m_preset == 1 ? assistant::openAiPreset() : assistant::openRouterPreset();
    }

    // Another provider: its default model, and no key (a key belongs to one provider).
    void setPreset(int index) {
        m_preset = std::clamp(index, 0, int(kPresetNames.size()) - 1);
        const std::string model = preset().chatModel;
        m_model.fill('\0');
        std::memcpy(m_model.data(), model.data(), std::min(model.size(), m_model.size() - 1));
        wipe(m_key);
    }

    // A new assistant for the current provider: the scripted one on the fake network and the section's clock, or the
    // live one on the platform's backend and real time. The conversation starts fresh either way, so that nothing
    // of a scripted conversation is sent to a provider.
    void makeAssistant() {
        if (m_assistant) wipe(m_assistant->settings().apiKey);
        m_assistant.reset();
        assistant::AssistantDesc desc;
        if (!m_live) {
            desc.fake = &m_scripted.network();
            desc.clock = [this] { return m_clock; };
        }
        m_assistant = std::make_unique<assistant::Assistant>(desc);
        assistant::Assistant& a = *m_assistant;
        if (m_live) {
            a.settings() = preset();
            a.settings().chatModel = m_model.data();
            a.settings().apiKey = m_key;
        } else {
            assistant::ProviderSettings scripted;
            scripted.name = "scripted";
            scripted.baseUrl = kScriptedBase;
            scripted.chatModel = "scripted";
            a.settings() = scripted;
        }
        a.limits().maxRounds = 4;
        a.setSystemPrompt(kSystemPrompt);
        a.setStateSummary([this] { return assistant::writeCompactJson(sceneJson()); });
        registerTools(a.tools());
    }

    void setLive(bool live) {
        if (live == m_live) return;
        if (live && (!liveAllowed() || m_key.empty() || m_model[0] == '\0')) {
            log::info("demo", "assistant: live not started ({})",
                      !liveAllowed() ? "not available in this run" : "no key or no model");
            return;
        }
        if (m_assistant && m_assistant->busy()) {
            m_assistant->cancel();
            takeEvents();
        }
        m_live = live;
        makeAssistant();
        addEntry({.kind = EntryKind::Note,
                  .text = live ? std::format("Live: {}, {}. A new conversation; your text, the scene's state and "
                                             "the tool list now go to {}.",
                                             m_assistant->settings().name, m_assistant->settings().chatModel,
                                             net::logUrl(m_assistant->settings().baseUrl))
                               : std::string("Scripted provider. A new conversation; nothing leaves this device.")});
    }

    bool ask(std::string text) {
        if (!m_assistant || m_assistant->busy()) return false;
        ++m_turn;
        m_turnErrors = 0;
        m_pieces = 0;
        m_partialSize = 0;
        m_noteRound = 0;
        m_stick = true;
        addEntry({.kind = EntryKind::Player, .text = text});
        if (const Result<void> asked = m_assistant->ask(std::move(text)); !asked) {
            addEntry({.kind = EntryKind::Failure, .text = asked.error()});
            return false;
        }
        return true;
    }

    void cancel() {
        if (!m_assistant || !m_assistant->busy()) return;
        m_assistant->cancel();
        takeEvents();
    }

    void newChat() {
        if (!m_assistant || m_assistant->busy()) return;
        m_assistant->clearHistory();
        m_log.clear();
    }

    void addEntry(Entry entry) {
        entry.turn = m_turn;
        if (m_log.size() >= 400) m_log.erase(m_log.begin(), m_log.begin() + 100);
        m_log.push_back(std::move(entry));
    }

    // The assistant's transitions since the last call, into the transcript.
    void takeEvents() {
        using assistant::EventKind;
        const assistant::Assistant& a = *m_assistant;
        for (const assistant::Event& event : m_assistant->takeEvents()) {
            switch (event.kind) {
            case EventKind::ToolStarted: {
                const assistant::ToolCallRecord& call = a.toolCalls()[event.tool];
                // What the model wrote before this round's calls.
                if (call.round != m_noteRound && !a.partialText().empty())
                    addEntry({.kind = EntryKind::Answer, .text = a.partialText()});
                m_noteRound = call.round;
                addEntry({.kind = EntryKind::Tool, .name = call.name, .arguments = call.arguments, .call = event.tool});
                break;
            }
            case EventKind::ToolFinished: {
                const assistant::ToolCallRecord& call = a.toolCalls()[event.tool];
                if (call.result.isError) ++m_turnErrors;
                for (Entry& entry : m_log) {
                    if (entry.kind != EntryKind::Tool || entry.turn != m_turn || entry.call != event.tool) continue;
                    entry.text = call.result.contentText();
                    if (entry.text.size() > 600) entry.text = entry.text.substr(0, 600) + " ...";
                    entry.error = call.result.isError;
                    entry.finished = true;
                }
                break;
            }
            case EventKind::Answered:
                ++m_answered;
                addEntry({.kind = EntryKind::Answer, .text = event.text});
                break;
            case EventKind::Failed:
                ++m_failed;
                addEntry(
                    {.kind = EntryKind::Failure,
                     .text = std::format("{}: {}", assistant::errorKindName(a.failure().kind), a.failure().message)});
                break;
            case EventKind::Cancelled:
                ++m_cancelled;
                addEntry({.kind = EntryKind::Note, .text = "Cancelled."});
                break;
            default: break;
            }
        }
    }

    // ------------------------------------------------------------------------------------------------------ the UI

    // The center of the last item, for the scenario's pointer commands.
    void note(std::string name) {
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        m_points.emplace_back(std::move(name), glm::vec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f));
    }

    void transcript() {
        const ImGuiIO& io = ImGui::GetIO();
        const float em = ImGui::GetFontSize();
        const assistant::Assistant& a = *m_assistant;
        bool userScrolled = ImGui::IsWindowHovered() && io.MouseWheel != 0.0f;
        if (m_log.empty() && !a.busy())
            ImGui::TextDisabled(m_live ? "Ask the model to change the workshop." : "Press a prompt, or type one.");
        for (std::size_t i = 0; i < m_log.size(); ++i) {
            const Entry& entry = m_log[i];
            switch (entry.kind) {
            case EntryKind::Player: wrapped(kPlayerColor, "> " + entry.text); break;
            case EntryKind::Answer: wrapped(entry.text); break;
            case EntryKind::Note: wrapped(kNoteColor, entry.text); break;
            case EntryKind::Failure: wrapped(kErrorColor, "Failed: " + entry.text); break;
            case EntryKind::Tool:
                ImGui::Indent(0.8f * em);
                wrapped(kToolColor, std::format("{} {}", entry.name, entry.arguments));
                if (!entry.finished)
                    ImGui::TextDisabled(entry.turn == m_turn && a.busy() ? "running" : "not run");
                else
                    wrapped(entry.error ? kErrorColor : kResultColor,
                            std::format("{} {}", entry.error ? "error:" : "=", entry.text));
                ImGui::Unindent(0.8f * em);
                break;
            }
        }
        // The model's text of this round as it arrives.
        if (a.state() == assistant::State::Thinking) {
            if (a.partialText().empty())
                ImGui::TextDisabled("thinking ...");
            else
                wrapped(a.partialText() + " _");
        }
        // A drag on the transcript scrolls it (a finger on a phone), not the sheet around it: an item over the view
        // takes the press. It covers what is in view and no more, so it adds nothing to the height that scrolls.
        const ImVec2 padding = ImGui::GetStyle().WindowPadding;
        const ImVec2 size = ImGui::GetWindowSize();
        const float bar = ImGui::GetScrollMaxY() > 0.0f ? ImGui::GetStyle().ScrollbarSize : 0.0f;
        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + padding.x, ImGui::GetWindowPos().y + padding.y));
        ImGui::InvisibleButton("##drag", ImVec2(std::max(size.x - 2.0f * padding.x - bar, 1.0f),
                                                std::max(size.y - 2.0f * padding.y, 1.0f)));
        float scroll = ImGui::GetScrollY();
        if (ImGui::IsItemActive() && io.MouseDelta.y != 0.0f) {
            scroll = std::clamp(scroll - io.MouseDelta.y, 0.0f, ImGui::GetScrollMaxY());
            ImGui::SetScrollY(scroll);
            userScrolled = true;
        }
        // New lines keep the end in view until the reader scrolls away from it.
        if (userScrolled) m_stick = scroll >= ImGui::GetScrollMaxY() - em;
        if (m_stick) ImGui::SetScrollY(ImGui::GetScrollMaxY() + 100.0f * em); // clamped to the new end
    }

    void chatTab(Context& c) {
        m_tab = 0;
        const ImGuiStyle& style = ImGui::GetStyle();
        const float em = ImGui::GetFontSize();
        assistant::Assistant& a = *m_assistant;
        const bool busy = a.busy();
        // A quarter of a wide window's height; less of a portrait phone's, whose sheet is its lower half.
        const app::WindowRect safe = c.app.safeArea();
        const bool portrait = safe.height > safe.width;
        const float height = std::clamp((portrait ? 0.17f : 0.26f) * float(safe.height), 5.5f * em, 12.0f * em);
        // Who answers, and the conversation with them.
        const auto conversation = [&] {
            if (m_live)
                wrapped(kNoteColor, std::format("Live: {}, {}", a.settings().name, a.settings().chatModel));
            else
                wrapped(kNoteColor, "Scripted provider: nothing leaves this device.");
            if (ImGui::BeginChild("##transcript", ImVec2(0.0f, height), ImGuiChildFlags_Borders)) transcript();
            ImGui::EndChild();
        };
        // A portrait phone's sheet opens at its top, with the about text first: there the line to type on and the
        // prompts come before the conversation, in view without a scroll, and the scene above shows what a turn
        // does. Everywhere else the conversation stands over its input line.
        const bool inputFirst = portrait && ImGui::GetWindowWidth() > 0.9f * float(safe.width);
        if (!inputFirst) conversation();

        // The input line: Enter or Send.
        const float sendWidth = ImGui::CalcTextSize("Send").x + 2.0f * style.FramePadding.x;
        ImGui::SetNextItemWidth(
            std::max(ImGui::GetContentRegionAvail().x - sendWidth - style.ItemSpacing.x, 6.0f * em));
        const bool entered = ImGui::InputTextWithHint("##ask", "Ask for a change in the workshop", m_input.data(),
                                                      m_input.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        note("input");
        // On a desktop the line keeps the keyboard for the next request; on a phone the keyboard goes.
        if (entered && !c.app.mobile()) ImGui::SetKeyboardFocusHere(-1);
        ImGui::SameLine();
        ImGui::BeginDisabled(busy);
        const bool send = ImGui::Button("Send");
        ImGui::EndDisabled();
        note("send");
        if ((entered || send) && !busy && m_input[0] != '\0') {
            ask(m_input.data());
            m_input.fill('\0');
        }

        // The example prompts, as many in a row as fit.
        const float rowEnd = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        ImGui::BeginDisabled(busy);
        for (std::size_t i = 0; i < kScripts.size(); ++i) {
            const float width = ImGui::CalcTextSize(kScripts[i].label).x + 2.0f * style.FramePadding.x;
            if (i > 0 && ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= rowEnd) ImGui::SameLine();
            if (ImGui::Button(kScripts[i].label)) ask(kScripts[i].prompt);
            ImGui::SetItemTooltip("%s", kScripts[i].prompt);
            note(std::format("prompt{}", i));
        }
        ImGui::EndDisabled();
        if (inputFirst) conversation();

        // The turn: its state and counters, and the way out of it.
        const assistant::Stats& turn = a.stats();
        std::string state = assistant::stateName(a.state());
        if (a.state() == assistant::State::CallingTool) state += " " + a.toolName();
        ImGui::TextWrapped("State: %s. Rounds %d (at most %d), tool calls %d, refused or failed %d.", state.c_str(),
                           turn.rounds, a.limits().maxRounds, turn.toolCalls, m_turnErrors);
        ImGui::BeginDisabled(!busy);
        if (ImGui::Button("Cancel")) cancel();
        ImGui::EndDisabled();
        note("cancel");
        ImGui::SameLine();
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("New chat")) newChat();
        ImGui::EndDisabled();
        note("new");
    }

    void toolsTab() {
        m_tab = 1;
        ImGui::TextWrapped("ToolRegistry::list(), the result of MCP's tools/list: %d tools, %d bytes. Every chat "
                           "request carries the names, descriptions and schemas; arguments are checked against the "
                           "schema before a tool runs.",
                           int(m_toolViews.size()), int(m_toolListBytes));
        for (std::size_t i = 0; i < m_toolViews.size(); ++i) {
            const ToolView& view = m_toolViews[i];
            ImGui::PushID(int(i));
            const bool open =
                ImGui::TreeNodeEx("##tool", i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0, "%s%s%s%s", view.name.c_str(),
                                  view.hints.empty() ? "" : "  (", view.hints.c_str(), view.hints.empty() ? "" : ")");
            if (open) {
                wrapped(view.description);
                ImGui::TextDisabled("inputSchema");
                wrapped(kToolColor, view.schema);
                if (!view.annotations.empty()) {
                    ImGui::TextDisabled("annotations");
                    wrapped(kToolColor, view.annotations);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }

    // The same changes by hand: what the tools do, without a model.
    void sceneTab() {
        m_tab = 2;
        ImGui::TextWrapped("The workshop by hand. The model reads these values at the start of every turn (the state "
                           "summary) and through get_scene.");
        bool lamp = false;
        lamp |= ImGui::Checkbox("Lamp on", &m_lampOn);
        ImGui::SetNextItemWidth(itemWidth());
        if (ImGui::BeginCombo("Lamp colour", kLampColors[std::size_t(m_lampColor)].name)) {
            for (std::size_t i = 0; i < kLampColors.size(); ++i)
                if (ImGui::Selectable(kLampColors[i].name, int(i) == m_lampColor)) {
                    m_lampColor = int(i);
                    lamp = true;
                }
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(itemWidth());
        lamp |= ImGui::SliderFloat("Lamp brightness", &m_lampBrightness, 0.0f, 1.0f, "%.2f");
        if (lamp) applyLamp();
        ImGui::SetNextItemWidth(itemWidth());
        float hour = m_hour;
        if (ImGui::SliderFloat("Time (h)", &hour, 0.0f, 23.99f, clockText(hour).c_str())) setHour(hour);
        ImGui::SetNextItemWidth(itemWidth());
        ImGui::Combo("Shape", &m_handShape, kShapes.data(), int(kShapes.size()));
        ImGui::SetNextItemWidth(itemWidth());
        if (ImGui::BeginCombo("Colour", kColors[std::size_t(m_handColor)].name)) {
            for (std::size_t i = 0; i < kColors.size(); ++i)
                if (ImGui::Selectable(kColors[i].name, int(i) == m_handColor)) m_handColor = int(i);
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(int(m_items.size()) >= kPlaces);
        if (ImGui::Button("Add")) addItem(m_handShape, m_handColor);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Clear the table")) clearItems();
    }

    void providerTab() {
        m_tab = 3;
        const bool busy = m_assistant->busy();
        wrapped(kNoteColor, m_live ? "Live is on." : "The scripted provider is on.");
        ImGui::TextWrapped("Scripted: a stand-in in this section answers through net::FakeNetwork with streamed chat "
                           "completions in a provider's shape. The request, the stream parser, the tool calls, the "
                           "schema check and the rounds are the engine's; no model is asked and nothing is sent.");
        float speed = m_scripted.speed();
        ImGui::SetNextItemWidth(itemWidth());
        if (ImGui::SliderFloat("Stream (characters/s)", &speed, 20.0f, 400.0f, "%.0f")) m_scripted.setSpeed(speed);

        ImGui::SeparatorText("Live");
        if (const std::string blocked = liveBlocked(); !blocked.empty()) {
            wrapped(blocked);
            return;
        }
        const assistant::ProviderSettings chosen = preset();
        ImGui::TextWrapped("An OpenAI-compatible provider with your own API key. Your text, the scene's state and the "
                           "tool list go to %s, at your cost. The key stays in this process's memory: it is not "
                           "saved, logged or shown again, and Reset section or quitting forgets it.",
                           net::logUrl(chosen.baseUrl).c_str());
        ImGui::BeginDisabled(m_live);
        ImGui::SetNextItemWidth(itemWidth() * 1.5f);
        int index = m_preset;
        if (ImGui::Combo("Provider", &index, kPresetNames.data(), int(kPresetNames.size())) && index != m_preset)
            setPreset(index);
        ImGui::SetNextItemWidth(itemWidth() * 1.5f);
        ImGui::InputText("Model", m_model.data(), m_model.size());
        ImGui::EndDisabled();
        if (m_key.empty()) {
            ImGui::SetNextItemWidth(itemWidth() * 1.5f);
            const bool entered =
                ImGui::InputTextWithHint("##key", "API key: type or paste it", m_keyInput.data(), m_keyInput.size(),
                                         ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            if ((ImGui::Button("Use key") || entered) && m_keyInput[0] != '\0') {
                m_key = m_keyInput.data();
                m_keyInput.fill('\0');
            }
        } else {
            ImGui::TextUnformatted("A key is set.");
            ImGui::SameLine();
            if (ImGui::Button("Forget key")) {
                setLive(false);
                wipe(m_key);
            }
        }
        if (m_live) {
            if (ImGui::Button("Back to scripted")) setLive(false);
        } else {
            ImGui::BeginDisabled(busy || m_key.empty() || m_model[0] == '\0');
            if (ImGui::Button("Start Live")) setLive(true);
            ImGui::EndDisabled();
        }
    }

    struct ToolView {
        std::string name;
        std::string description;
        std::string schema;      // indented JSON
        std::string annotations; // one line of JSON
        std::string hints;       // "read-only", "destructive, idempotent"
    };

    std::optional<Scene> m_scene;
    MeshId m_box, m_ball, m_ring, m_tube, m_disk;
    MaterialId m_objectMaterial, m_bulbMaterial;
    LightId m_sun, m_lamp;

    // The workshop.
    bool m_lampOn = true;
    int m_lampColor = 1;
    float m_lampBrightness = 0.8f;
    float m_hour = 15.0f;
    std::vector<Item> m_items;
    int m_nextId = 1;
    int m_handShape = 0, m_handColor = 0;

    // The assistant. The scripted provider's fake network outlives the assistant, whose client sends to it.
    ScriptedProvider m_scripted;
    std::unique_ptr<assistant::Assistant> m_assistant;
    double m_clock = 0.0; // the scripted provider's time: the section's frames
    std::vector<ToolView> m_toolViews;
    std::size_t m_toolListBytes = 0;
    bool m_automated = false;
    bool m_backend = false; // a network backend in this build (not asked in automated runs)
    std::string m_backendName = "none";
    bool m_live = false;
    int m_preset = 0;
    std::array<char, 96> m_model{};
    std::array<char, 256> m_keyInput{};
    std::string m_key; // memory only: never written, logged or shown

    // The transcript and the turn's counters.
    std::vector<Entry> m_log;
    std::uint32_t m_turn = 0;
    int m_turnErrors = 0; // tool calls of the turn that were refused by the schema check or failed
    int m_pieces = 0;     // frames of the turn in which the model's text grew
    std::size_t m_partialSize = 0;
    int m_noteRound = 0;
    int m_answered = 0, m_failed = 0, m_cancelled = 0;
    std::array<char, 256> m_input{};
    bool m_stick = true;
    int m_tab = 0;
    int m_selectTab = -1;
    std::vector<std::pair<std::string, glm::vec2>> m_points;
};

} // namespace

std::unique_ptr<Section> makeAssistantSection() { return std::make_unique<AssistantSection>(); }

} // namespace demo
