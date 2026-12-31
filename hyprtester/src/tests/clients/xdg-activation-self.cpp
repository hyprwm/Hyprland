#include "../shared.hpp"
#include "../../shared.hpp"
#include "../../hyprctlCompat.hpp"
#include "tests.hpp"
#include "build.hpp"

#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

static constexpr const char* ACTIVATION_CLIENT_CLASS = "xdg-activation-self";

// Drives hyprtester/clients/xdg-activation-self (stdin: "activate <id>" / "exit"; stdout: "ready", "serial <n>", "activated <id> empty=<0|1>").
class CActivationSelfClient {
  public:
    CActivationSelfClient() {
        int toChild[2]   = {-1, -1};
        int fromChild[2] = {-1, -1};
        if (pipe2(toChild, O_CLOEXEC) < 0 || pipe2(fromChild, O_CLOEXEC) < 0)
            return;

        const std::string PATH = std::string{binaryDir} + "/xdg-activation-self";

        m_pid = fork();
        if (m_pid < 0)
            return;

        if (m_pid == 0) {
            dup2(toChild[0], STDIN_FILENO);
            dup2(fromChild[1], STDOUT_FILENO);
            setenv("WAYLAND_DISPLAY", WLDISPLAY.c_str(), 1);
            execl(PATH.c_str(), PATH.c_str(), nullptr);
            _exit(127);
        }

        close(toChild[0]);
        close(fromChild[1]);
        m_in  = toChild[1];
        m_out = fromChild[0];
    }

    ~CActivationSelfClient() {
        if (m_in >= 0)
            close(m_in); // EOF -> client exits
        if (m_out >= 0)
            close(m_out);
        if (m_pid <= 0)
            return;
        for (int i = 0; i < 40; ++i) {
            if (waitpid(m_pid, nullptr, WNOHANG) != 0)
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        kill(m_pid, SIGKILL);
        waitpid(m_pid, nullptr, 0);
    }

    CActivationSelfClient(const CActivationSelfClient&)            = delete;
    CActivationSelfClient& operator=(const CActivationSelfClient&) = delete;

    bool                   started() const {
        return m_pid > 0 && m_in >= 0 && m_out >= 0;
    }

    bool send(const std::string& cmd) const {
        const std::string LINE = cmd + "\n";
        return write(m_in, LINE.data(), LINE.size()) == static_cast<ssize_t>(LINE.size());
    }

    // True once the client has reported at least one enter serial (also if it was printed before we asked).
    bool waitForSerial(int timeoutMs = 5000) {
        return m_serialSeen || (waitLine("serial", timeoutMs).has_value());
    }

    // Returns the first line starting with `prefix`, or nullopt on timeout / EOF. Skipped "serial" lines are remembered.
    std::optional<std::string> waitLine(const std::string& prefix, int timeoutMs = 5000) {
        const auto DEADLINE = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (true) {
            while (true) {
                const auto END = m_buf.find('\n');
                if (END == std::string::npos)
                    break;
                std::string line = m_buf.substr(0, END);
                m_buf.erase(0, END + 1);
                if (line.starts_with("serial"))
                    m_serialSeen = true;
                if (line.starts_with(prefix))
                    return line;
            }

            const auto LEFT = std::chrono::duration_cast<std::chrono::milliseconds>(DEADLINE - std::chrono::steady_clock::now()).count();
            if (LEFT <= 0)
                return std::nullopt;

            pollfd pfd = {.fd = m_out, .events = POLLIN, .revents = 0};
            if (poll(&pfd, 1, static_cast<int>(LEFT)) <= 0)
                return std::nullopt;

            char       tmp[512];
            const auto N = read(m_out, tmp, sizeof(tmp));
            if (N <= 0)
                return std::nullopt;
            m_buf.append(tmp, static_cast<size_t>(N));
        }
    }

  private:
    pid_t       m_pid        = -1;
    int         m_in         = -1;
    int         m_out        = -1;
    bool        m_serialSeen = false;
    std::string m_buf;
};

static void logLine(const std::string& s) {
    NLog::green("{}", s);
}

static bool waitFor(const std::function<bool()>& pred, int timeoutMs = 3000) {
    const auto DEADLINE = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < DEADLINE) {
        if (pred())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return pred();
}

static std::string activeWindowClass() {
    return Tests::getAttribute(getFromSocket("/activewindow"), "class");
}

// True if the monitor currently shows the special workspace `name`.
// Looks at the "special workspace" line of /monitors, falls back to a "special:<name>" substring.
static bool specialShown(const std::string& name) {
    const auto OUT = getFromSocket("/monitors");
    size_t     pos = 0;
    while ((pos = OUT.find("special workspace", pos)) != std::string::npos) {
        const auto END  = OUT.find('\n', pos);
        const auto LINE = OUT.substr(pos, END == std::string::npos ? std::string::npos : END - pos);
        if (LINE.contains(name))
            return true;
        if (END == std::string::npos)
            break;
        pos = END;
    }
    return OUT.contains(std::format("special:{}", name));
}

static void toggleSpecial(const std::string& name) {
    const auto RES = getFromSocket(std::format("/dispatch hl.dsp.workspace.toggle_special('{}')", name));
    logLine(std::format("toggle_special({}) -> {}", name, RES));
}

// Accepts both "workspace N (N)" and "workspace ID N (N)".
static bool onWorkspace(const std::string& id) {
    const auto OUT = getFromSocket("/activeworkspace");
    return OUT.contains(std::format("workspace {} ({})", id, id)) || OUT.contains(std::format("workspace ID {} ({})", id, id));
}

static void focusWorkspace(const std::string& id) {
    const auto RES = getFromSocket(std::format("/dispatch hl.dsp.focus({{ workspace = '{}' }})", id));
    logLine(std::format("focus workspace {} -> {}", id, RES));
}

// hl.get_scrolling_offset() on the focused monitor's current (possibly special) workspace. nil -> nullopt.
static std::optional<double> getScrollingOffset() {
    std::string out = getFromSocket("/repl hl.get_scrolling_offset()");
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back())))
        out.pop_back();
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.front())))
        out.erase(out.begin());
    if (out.empty() || out.starts_with("nil"))
        return std::nullopt;
    char*        end = nullptr;
    const double V   = std::strtod(out.c_str(), &end);
    if (end == out.c_str())
        return std::nullopt;
    return V;
}

static std::string offsetStr(const std::optional<double>& o) {
    return o ? std::format("{}", *o) : "nil";
}

static bool sameOffset(const std::optional<double>& a, const std::optional<double>& b) {
    return a && b && std::abs(*a - *b) < 0.5;
}

// Viewport at the leftmost window ("a"), client out of view. If `ensureSpecial` is set, that special workspace is (re)opened first.
static std::optional<double> resetViewport(const char* ensureSpecial) {
    if (ensureSpecial && !specialShown(ensureSpecial))
        toggleSpecial(ensureSpecial);
    getFromSocket("/dispatch hl.dsp.focus({ window = 'class:a' })");
    waitFor([] { return activeWindowClass() == "a"; });
    getFromSocket("/dispatch hl.dsp.layout('fit_into_view')");
    return getScrollingOffset();
}

// Asks the client to activate itself.
static bool activateClient(CActivationSelfClient& client, int& requestID) {
    ++requestID;
    if (!client.send(std::format("activate {}", requestID)))
        return false;
    if (!client.waitLine(std::format("activated {} ", requestID)))
        return false;
    return true;
}

// Logs and checks the viewport offset after an activation, for EVERY follow_focus value (0, 1, 2):
// the viewport must have moved away from `initial` (and match `expected` if given).
static bool viewportMoved(const char* label, int followFocus, const std::optional<double>& initial, const std::optional<double>& expected) {
    const auto OFFSET = getScrollingOffset();
    logLine(std::format("{} (follow_focus={}): initial offset = {}, after activation = {}, activewindow at = {}", label, followFocus, offsetStr(initial), offsetStr(OFFSET),
                        Tests::getAttribute(getFromSocket("/activewindow"), "at")));
    if (!initial || !OFFSET || std::abs(*OFFSET - *initial) <= 0.5)
        return false;
    if (expected && std::abs(*OFFSET - *expected) > 0.5)
        return false;
    return true;
}

// preTestCleanup only runs between TEST_CASEs, so each follow_focus iteration cleans up after itself.
static void cleanupActivationScenario(std::unique_ptr<CActivationSelfClient>& client, const char* special) {
    if (special && specialShown(special))
        toggleSpecial(special);
    client.reset();
    Tests::killAllWindows();
    Tests::waitUntilWindowsN(0);
    getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })");
}

// Test 1: windows on a normal workspace. Activation from (a) same workspace, (b) another normal workspace, (c) a special workspace.
TEST_CASE(scrolling_activate_viewport) {
    // Measured on the 1920x1080 headless monitor.
    static constexpr std::optional<double> EXPECTED_ACTIVATED_OFFSET = 940.0;

    OK(getFromSocket("r/eval hl.config({ general = { layout = 'scrolling' } })"));
    OK(getFromSocket("r/eval hl.config({ misc = { focus_on_activate = true } })"));

    for (const int FF : {0, 1, 2}) {
        logLine(std::format("scrolling_activate_viewport: follow_focus = {}", FF));
        OK(getFromSocket(std::format("r/eval hl.config({{ scrolling = {{ follow_focus = {} }} }})", FF)));

        // ---- setup: [a][b][client], client rightmost ----
        SPAWN_KITTY("a");
        SPAWN_KITTY("b");
        auto       client   = std::make_unique<CActivationSelfClient>();
        const bool READY_OK = client->started() && client->waitLine("ready").has_value();
        EXPECT(READY_OK, true);
        if (!READY_OK) {
            cleanupActivationScenario(client, "scroll_S");
            continue;
        }
        Tests::waitUntilWindowsN(3);

        // Give the client a keyboard-enter serial (the client records the latest one).
        OK(getFromSocket(std::format("/dispatch hl.dsp.focus({{ window = 'class:{}' }})", ACTIVATION_CLIENT_CLASS)));
        const bool SERIAL_OK = client->waitForSerial();
        EXPECT(SERIAL_OK, true);
        const bool FOCUS_OK = waitFor([] { return activeWindowClass() == ACTIVATION_CLIENT_CLASS; });
        EXPECT(FOCUS_OK, true);
        if (!SERIAL_OK || !FOCUS_OK) {
            cleanupActivationScenario(client, "scroll_S");
            continue;
        }

        int        requestID = 0;
        const auto INITIAL   = resetViewport(nullptr);
        EXPECT(INITIAL.has_value(), true);

        // ---- a) same workspace ----
        EXPECT(activateClient(*client, requestID), true);
        EXPECT(activeWindowClass(), std::string{ACTIVATION_CLIENT_CLASS});
        EXPECT(viewportMoved("same workspace", FF, INITIAL, EXPECTED_ACTIVATED_OFFSET), true);

        // ---- b) different (normal) workspace ----
        const auto INITIAL_B = resetViewport(nullptr);
        EXPECT(sameOffset(INITIAL_B, INITIAL), true);
        focusWorkspace("2");
        EXPECT(onWorkspace("2"), true);
        EXPECT(activateClient(*client, requestID), true);
        EXPECT(waitFor([] { return onWorkspace("1"); }), true);
        EXPECT(activeWindowClass(), std::string{ACTIVATION_CLIENT_CLASS});
        EXPECT(viewportMoved("different workspace", FF, INITIAL_B, EXPECTED_ACTIVATED_OFFSET), true);

        // ---- c) different (special) workspace ----
        const auto INITIAL_C = resetViewport(nullptr);
        EXPECT(sameOffset(INITIAL_C, INITIAL), true);
        toggleSpecial("scroll_S");
        EXPECT(specialShown("scroll_S"), true);
        EXPECT(activateClient(*client, requestID), true);
        EXPECT(waitFor([] { return !specialShown("scroll_S"); }), true);
        EXPECT(onWorkspace("1"), true);
        EXPECT(activeWindowClass(), std::string{ACTIVATION_CLIENT_CLASS});
        EXPECT(viewportMoved("different special workspace", FF, INITIAL_C, EXPECTED_ACTIVATED_OFFSET), true);

        cleanupActivationScenario(client, "scroll_S");
    }
}

// Test 2: windows living inside a SPECIAL workspace. Activation from (1) another special workspace, (2) a normal workspace.
TEST_CASE(scrolling_activate_viewport_special) {
    static constexpr std::optional<double> EXPECTED_ACTIVATED_OFFSET = std::nullopt; // fill in after one run
    static constexpr const char*           WS_A                      = "scroll_A";   // holds the windows
    static constexpr const char*           WS_B                      = "scroll_B";   // other special

    OK(getFromSocket("r/eval hl.config({ general = { layout = 'scrolling' } })"));
    OK(getFromSocket("r/eval hl.config({ misc = { focus_on_activate = true } })"));

    for (const int FF : {0, 1, 2}) {
        logLine(std::format("scrolling_activate_viewport_special: follow_focus = {}", FF));
        OK(getFromSocket(std::format("r/eval hl.config({{ scrolling = {{ follow_focus = {} }} }})", FF)));

        // ---- setup: open special A, windows spawn into it: [a][b][client] ----
        toggleSpecial(WS_A);
        EXPECT(specialShown(WS_A), true);

        SPAWN_KITTY("a");
        SPAWN_KITTY("b");
        auto       client   = std::make_unique<CActivationSelfClient>();
        const bool READY_OK = client->started() && client->waitLine("ready").has_value();
        EXPECT(READY_OK, true);
        if (!READY_OK) {
            cleanupActivationScenario(client, WS_A);
            continue;
        }
        Tests::waitUntilWindowsN(3);

        OK(getFromSocket(std::format("/dispatch hl.dsp.focus({{ window = 'class:{}' }})", ACTIVATION_CLIENT_CLASS)));
        const bool SERIAL_OK = client->waitForSerial();
        EXPECT(SERIAL_OK, true);
        const bool FOCUS_OK = waitFor([] { return activeWindowClass() == ACTIVATION_CLIENT_CLASS; });
        EXPECT(FOCUS_OK, true);
        if (!SERIAL_OK || !FOCUS_OK) {
            cleanupActivationScenario(client, WS_A);
            continue;
        }

        int        requestID = 0;
        const auto INITIAL   = resetViewport(WS_A);
        EXPECT(INITIAL.has_value(), true);

        // ---- special <-> special: show B on top of A, activate the client living in A ----
        toggleSpecial(WS_B);
        EXPECT(specialShown(WS_B), true);
        EXPECT(specialShown(WS_A), false);
        EXPECT(activateClient(*client, requestID), true);
        EXPECT(waitFor([&] { return specialShown(WS_A) && !specialShown(WS_B); }), true);
        EXPECT(activeWindowClass(), std::string{ACTIVATION_CLIENT_CLASS});
        EXPECT(viewportMoved("special -> other special", FF, INITIAL, EXPECTED_ACTIVATED_OFFSET), true);

        // ---- special <-> normal: close A, sit on normal workspace 2, activate ----
        const auto INITIAL_N = resetViewport(WS_A); // reopens A if needed
        EXPECT(sameOffset(INITIAL_N, INITIAL), true);
        toggleSpecial(WS_A); // hide A
        focusWorkspace("2");
        EXPECT(specialShown(WS_A), false);
        EXPECT(onWorkspace("2"), true);
        EXPECT(activateClient(*client, requestID), true);
        EXPECT(waitFor([&] { return specialShown(WS_A); }), true); // special opens on the focused monitor
        EXPECT(activeWindowClass(), std::string{ACTIVATION_CLIENT_CLASS});
        EXPECT(viewportMoved("special -> normal", FF, INITIAL_N, EXPECTED_ACTIVATED_OFFSET), true);

        cleanupActivationScenario(client, WS_A);
    }
}