#include "SystemInfo.hpp"
#include "../../helpers/MiscFunctions.hpp"
#include "../../helpers/Format.hpp"
#include "../../helpers/CMType.hpp"
#include "../../helpers/fs/FsUtils.hpp"
#include "../../helpers/string/StringUtils.hpp"

#include "../../Compositor.hpp"
#include "../../core/Display.hpp"
#include "../../version.h"
#include "../../plugins/PluginAPI.hpp"
#include "../../plugins/PluginSystem.hpp"
#include "../../gpu/Device.hpp"
#include "../../render/OpenGL.hpp"
#include "../../config/ConfigManager.hpp"
#include "../../config/values/ConfigValues.hpp"
#include "../../state/MonitorState.hpp"
#include "../../state/workspace/State.hpp"
#include "../../output/Monitor.hpp"
#include "../../output/MonitorScanoutController.hpp"
#include "../../desktop/state/WindowState.hpp"
#include "../../desktop/state/LayerState.hpp"
#include "../../xwayland/XWayland.hpp"

#include <hyprutils/string/String.hpp>
#include <hyprutils/string/VarList.hpp>

#include <sys/utsname.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <ranges>
#include <span>
#include <sstream>
#include <thread>
#include <typeindex>

#ifdef __GLIBC__
#include <gnu/libc-version.h>
#endif

extern "C" {
#include <xf86drm.h>
}

using namespace Hyprutils::String;

/*
    Fingerprint legend. "+" = yes, "-" = no, "?" = unknown. Spaces inside values are replaced with "_".

    HL   <version> @<branch> #<commit>[*dirty] t<tag> c<commits> d<commit date> b:<rel|dbg>[+nix][-xw][+asan] B:<backend> ses<session> pp:<parent process>
         sd<systemd managed> ↑<uptime> X:e<enabled>r<running>
    MSG  commit message
    ABI  plugin ABI hash
    CFG  <provider> e<errors> d<deprecations> sm<safe mode> sl<start locked> CR<crash reports> W<windows> WS<workspaces> L<layers> M<monitors>
    PLG  <plugin>@<version>...
    R    <gl version> [<gl renderer>] ES<explicit sync> MOD<modifiers> FP16 F<dmabuf formats> SO<display node syncobj>/<render node syncobj> SW<software> MG<multi-gpu>
    N    G<gpus> <node>[*primary]=<driver><version>... rn=<render node> [nv:<nvidia version>/ms<nvidia_drm.modeset>fb<nvidia_drm.fbdev>]
    PCI  <vendor>:<device>/<subvendor>:<subdevice>@<nodes>, or of:<compatible>@<nodes> for non-pci devices
    K    <sys>/<release>/<arch> kv:<kernel build> T:<taint mask> cc:<compiler> lc:<libc> cxx:<c++ stdlib> O<optimized>
    OS   <id>/<version id>/<build id>/<variant id>
    HW   <cpu> c<threads> m<ram GiB> s<swap GiB>
    LIB  build-time versions, "built>system" when the system pkg-config version differs
    M<n> <name> [<make>/<model>] <WxH@Hz> s<scale> t<transform> <format> 10<10bit> V(c<capable>a<active>) H(c<capable>a<active>) E(h<hdr>c<chroma>b<bt2020>)
         cm:<preset> br<sdr brightness> TR<tearing> DS<direct scanout> HC<hw cursors> EX<explicit> MG<multi-gpu> mir:<mirror of> dp<dpms> en<enabled> nd<non-desktop>
         be:<backend>
    ENV  allowlisted env, $HOME is replaced with ~
    KCL  gpu-related kernel cmdline
    P    running xdg-desktop-portals, xdp = the frontend
    OPT  render-relevant options set by the user
*/

static constexpr auto ENV_PREFIXES = std::to_array<std::string_view>({
    "AQ_",
    "HYPRLAND_",
    "WLR_",
    "__GL_",
    "__GLX_",
    "__EGL_",
    "MESA_",
    "GBM_",
    "LIBVA_",
    "VDPAU_",
    "NVD_",
    "QT_QPA_",
    "GDK_BACKEND",
    "GDK_SCALE",
    "SDL_VIDEODRIVER",
    "ELECTRON_OZONE",
    "LIBSEAT_",
    "WAYLAND_DEBUG",
    "NIXOS_OZONE_WL",
    "XDG_SESSION_TYPE",
    "XDG_SESSION_DESKTOP",
    "XDG_CURRENT_DESKTOP",
    "XCURSOR_THEME",
    "XCURSOR_SIZE",
    "HYPRCURSOR_THEME",
    "HYPRCURSOR_SIZE",
});

static constexpr auto ENV_BLOCKED = std::to_array<std::string_view>({
    "HYPRLAND_INSTANCE_SIGNATURE",
});

static constexpr auto KCL_PREFIXES = std::to_array<std::string_view>({
    "nvidia",
    "amdgpu.",
    "radeon.",
    "i915.",
    "xe.",
    "nouveau.",
    "drm.",
    "video=",
    "nomodeset",
    "modprobe.blacklist=",
    "module_blacklist=",
    "initcall_blacklist=",
});

static constexpr auto OPT_PREFIXES = std::to_array<std::string_view>({
    "render:",
    "opengl:",
    "debug:",
    "quirks:",
    "experimental:",
    "xwayland:",
    "cursor:no_hardware_cursors",
    "cursor:use_cpu_buffer",
    "cursor:no_break_fs_vrr",
    "general:allow_tearing",
    "misc:vrr",
    "misc:vfr",
});

static char           yn(bool b) {
    return b ? '+' : '-';
}

static bool startsWithAny(std::string_view str, std::span<const std::string_view> prefixes) {
    return std::ranges::any_of(prefixes, [str](const auto& p) { return str.starts_with(p); });
}

static std::string join(const std::vector<std::string>& items, std::string_view separator) {
    std::string result;

    for (const auto& i : items) {
        if (!result.empty())
            result += separator;

        result += i;
    }

    return result;
}

static std::string joinTagged(std::string_view tag, const std::vector<std::string>& items) {
    return std::string{tag} + join(items, " ");
}

static std::string noSpaces(std::string str) {
    std::ranges::replace(str, ' ', '_');
    return str;
}

static std::string stripQuotes(std::string str) {
    if (str.size() >= 2 && (str.front() == '"' || str.front() == '\'') && str.back() == str.front())
        return str.substr(1, str.size() - 2);

    return str;
}

static std::string firstLine(const std::string& path) {
    const auto DATA = NFsUtils::readFileAsString(path);
    if (!DATA)
        return "?";

    return DATA->substr(0, DATA->find('\n'));
}

template <typename T>
static std::optional<T> parseNumber(std::string_view str) {
    T          result{};
    const auto RES = std::from_chars(str.data(), str.data() + str.size(), result);
    if (RES.ec != std::errc{})
        return std::nullopt;

    return result;
}

// returns the value after "key:" in files like /proc/cpuinfo or /proc/meminfo
static std::optional<std::string> procField(const std::string& data, std::string_view key) {
    std::istringstream stream(data);
    std::string        line;

    while (std::getline(stream, line)) {
        if (!line.starts_with(key))
            continue;

        const auto COLON = line.find(':');
        if (COLON == std::string::npos)
            continue;

        return trim(line.substr(COLON + 1));
    }

    return std::nullopt;
}

static std::string sanitizeHome(std::string str) {
    const auto* HOME = getenv("HOME");
    if (!HOME || std::string_view{HOME}.size() <= 1)
        return str;

    replaceInString(str, HOME, "~");
    return str;
}

static std::string fmtDuration(uint64_t secs) {
    const auto D = secs / 86400, H = (secs / 3600) % 24, M = (secs / 60) % 60;

    if (D)
        return std::format("{}d{}h{}m", D, H, M);

    if (H)
        return std::format("{}h{}m", H, M);

    return std::format("{}m{}s", M, secs % 60);
}

static std::string processUptime() {
    const auto STAT   = NFsUtils::readFileAsString("/proc/self/stat");
    const auto UPTIME = NFsUtils::readFileAsString("/proc/uptime");

    if (!STAT || !UPTIME)
        return "?";

    // skip the comm field, it can contain spaces
    const auto COMMEND = STAT->rfind(')');
    if (COMMEND == std::string::npos || COMMEND + 2 >= STAT->size())
        return "?";

    // fields[0] is field 3 (state), starttime is field 22
    CVarList   fields(STAT->substr(COMMEND + 2), 0, ' ');
    const auto START = parseNumber<uint64_t>(fields[19]);
    const auto SYSUP = parseNumber<double>(UPTIME->substr(0, UPTIME->find(' ')));
    const auto TICKS = sysconf(_SC_CLK_TCK);

    if (!START || !SYSUP || TICKS <= 0)
        return "?";

    const auto STARTSECS = *START / sc<uint64_t>(TICKS);
    const auto UPSECS    = sc<uint64_t>(*SYSUP);

    return UPSECS >= STARTSECS ? fmtDuration(UPSECS - STARTSECS) : "?";
}

static size_t crashReportCount() {
    const auto*           CACHE = getenv("XDG_CACHE_HOME");
    const auto*           HOME  = getenv("HOME");
    std::filesystem::path dir;

    if (CACHE && CACHE[0] != '\0')
        dir = std::filesystem::path{CACHE} / "hyprland";
    else if (HOME && HOME[0] != '\0')
        dir = std::filesystem::path{HOME} / ".cache" / "hyprland";
    else
        return 0;

    size_t          count = 0;
    std::error_code ec;

    for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        if (it->path().filename().string().starts_with("hyprlandCrashReport"))
            count++;
    }

    return count;
}

static std::string fdNodeName(int fd) {
    if (fd < 0)
        return "-";

    std::error_code ec;
    const auto      PATH = std::filesystem::read_symlink(std::format("/proc/self/fd/{}", fd), ec);

    return ec ? "?" : PATH.filename().string();
}

static std::string drmDriver(int fd) {
    const std::unique_ptr<drmVersion, decltype(&drmFreeVersion)> VERSION{drmGetVersion(fd), drmFreeVersion};

    if (!VERSION)
        return "?";

    return std::format("{}{}.{}.{}", std::string_view{VERSION->name, sc<size_t>(VERSION->name_len)}, VERSION->version_major, VERSION->version_minor, VERSION->version_patchlevel);
}

static std::string lineHyprland() {
    std::string build = ISDEBUG ? "dbg" : "rel";

#ifdef BUILT_WITH_NIX
    build += "+nix";
#endif

#ifdef NO_XWAYLAND
    build += "-xw";
#endif

#if defined(__SANITIZE_ADDRESS__)
    build += "+asan";
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
    build += "+asan";
#endif
#endif

    std::string backend = "?";
    bool        session = false;

    if (const auto& D = Core::display(); D && D->backend()) {
        session = D->backend()->hasSession();

        for (const auto& impl : D->backend()->getImplementations()) {
            if (impl->type() == Aquamarine::AQ_BACKEND_NULL || impl->type() == Aquamarine::AQ_BACKEND_HEADLESS)
                continue;

            backend = StringUtils::backendStr(impl->type());
            break;
        }
    }

    bool xwEnabled = false, xwRunning = false;

    if (const auto& XW = XWayland::xwayland(); XW) {
        xwEnabled = XW->enabled();
#ifndef NO_XWAYLAND
        xwRunning = XW->m_server && XW->m_server->m_xwaylandClient;
#endif
    }

    return std::format("HL:{} @{} #{}{} t{} c{} d{} b:{} B:{} ses{} pp:{} sd{} ↑{} X:e{}r{}", HYPRLAND_VERSION, GIT_BRANCH, GIT_COMMIT_HASH,
                       std::string_view{GIT_DIRTY} == "dirty" ? "*" : "", GIT_TAG, GIT_COMMITS, noSpaces(GIT_COMMIT_DATE), build, backend, yn(session),
                       firstLine(std::format("/proc/{}/comm", getppid())), yn(getenv("MANAGERPID")), processUptime(), yn(xwEnabled), yn(xwRunning));
}

static std::string lineCommitMessage() {
    return std::format("MSG:{}", trim(GIT_COMMIT_MESSAGE));
}

static std::string lineABI() {
    return std::format("ABI:{}", __hyprland_api_get_hash());
}

static std::string lineConfig() {
    std::string result = "CFG:";

    if (const auto& CFG = Config::mgr(); CFG) {
        const auto ERRORS = CFG->getErrors();
        result += std::format("{} e{} d{}", Config::typeToString(CFG->type()), ERRORS.empty() ? 0 : std::ranges::count(ERRORS, '\n') + 1, CFG->deprecationNotices().size());
    } else
        result += "?";

    if (const auto& C = Core::compositor(); C)
        result += std::format(" sm{} sl{}", yn(C->m_safeMode), yn(C->m_startLocked));

    result += std::format(" CR{}", crashReportCount());

    if (Desktop::windowState())
        result += std::format(" W{}", Desktop::windowState()->windows().size());

    if (State::Workspace::state())
        result += std::format(" WS{}", std::ranges::distance(State::Workspace::state()->workspaces()));

    if (Desktop::layerState())
        result += std::format(" L{}", Desktop::layerState()->layers().size());

    if (State::monitorState())
        result += std::format(" M{}", State::monitorState()->monitors().size());

    return result;
}

static std::string linePlugins() {
    if (!Plugins::system())
        return "PLG:?";

    std::vector<std::string> plugins;

    for (const auto& pl : Plugins::system()->getAllPlugins()) {
        plugins.emplace_back(std::format("{}@{}", noSpaces(pl->m_name), noSpaces(pl->m_version)));
    }

    return joinTagged("PLG:", plugins);
}

static std::string lineRenderer() {
    const auto& GL = Render::GL::gl();
    if (!GL)
        return "R:?";

    GL->makeEGLCurrent();

    const auto glString = [](GLenum name) -> std::string {
        const auto* STR = rc<const char*>(glGetString(name));
        return STR ? STR : "?";
    };

    auto version = glString(GL_VERSION);
    if (version.starts_with("OpenGL ES "))
        version = version.substr(10);

    const auto  FORMATS   = GL->getDRMFormats();
    const bool  MODIFIERS = std::ranges::any_of(FORMATS, [](const auto& f) { return !f.modifiers.empty(); });

    std::string result =
        std::format("R:{} [{}] ES{} MOD{} FP16{} F{}", version, glString(GL_RENDERER), yn(GL->explicitSyncSupported()), yn(MODIFIERS), yn(GL->fp16Supported()), FORMATS.size());

    if (const auto& D = Core::display(); D)
        result += std::format(" SO{}/{}", yn(D->drmData().primary.syncobjTimeline), yn(D->drmData().renderNode.syncobjTimeline));

    if (const auto DEV = GPU::device(); DEV)
        result += std::format(" SW{} VM{} MG{}", yn(sc<bool>(DEV->vendors() & GPU::eGPUVendor::SOFTWARE)), yn(sc<bool>(DEV->vendors() & GPU::eGPUVendor::VIRTUAL)),
                              yn(sc<bool>(DEV->features() & GPU::eGPUFeature::MULTI_GPU)));

    return result;
}

static std::string lineGPUs() {
    const auto& D = Core::display();
    if (!D || !D->backend())
        return "N:?";

    const auto& DRM     = D->drmData();
    const auto  PRIMARY = fdNodeName(DRM.primary.fd);
    std::string gpus;
    size_t      count = 0;

    if (D->backend()->hasSession()) {
        for (const auto& dev : D->backend()->session->sessionDevices) {
            if (dev->fd < 0)
                continue;

            const auto NODE = fdNodeName(dev->fd);
            gpus += std::format(" {}{}={}", NODE, NODE == PRIMARY ? "*" : "", drmDriver(dev->fd));
            count++;
        }
    } else if (DRM.primary.fd >= 0) {
        gpus += std::format(" {}*={}", PRIMARY, drmDriver(DRM.primary.fd));
        count++;
    }

    std::string result = std::format("N:G{}{} rn={}", count, gpus, fdNodeName(DRM.renderNode.fd));

    if (std::error_code ec; std::filesystem::exists("/sys/module/nvidia_drm", ec))
        result += std::format(" nv:{}/ms{}fb{}", firstLine("/sys/module/nvidia/version"), firstLine("/sys/module/nvidia_drm/parameters/modeset"),
                              firstLine("/sys/module/nvidia_drm/parameters/fbdev"));

    return result;
}

#if defined(__DragonFly__) || defined(__FreeBSD__)
static std::string lineDevices() {
    std::vector<std::string> devices;

    // vgapci0@pci0:1:0:0: class=0x030000 rev=0xc8 hdr=0x00 vendor=0x1002 device=0x744c subvendor=0x1da2 subdevice=0xe471
    for (const auto& line : CVarList(execAndGet("pciconf -l"), 0, '\n')) {
        if (!line.starts_with("vgapci"))
            continue;

        std::map<std::string, std::string> values;

        for (const auto& token : CVarList(line, 0, ' ')) {
            const auto EQ = token.find('=');
            if (EQ == std::string::npos)
                continue;

            auto value = token.substr(EQ + 1);
            if (value.starts_with("0x"))
                value = value.substr(2);

            values[token.substr(0, EQ)] = value;
        }

        devices.emplace_back(std::format("{}:{}/{}:{}@{}", values["vendor"], values["device"], values["subvendor"], values["subdevice"], line.substr(0, line.find('@'))));
    }

    return joinTagged("PCI:", devices);
}
#else
static std::string sysfsHex(const std::filesystem::path& path) {
    const auto VALUE = firstLine(path);
    return VALUE.starts_with("0x") ? VALUE.substr(2) : VALUE;
}

static bool isDRMNode(const std::string& name) {
    if (name.starts_with("card"))
        return isNumber(name.substr(4));

    if (name.starts_with("renderD"))
        return isNumber(name.substr(7));

    return false;
}

static std::string lineDevices() {
    std::map<std::filesystem::path, std::vector<std::string> > nodesByDevice;
    std::error_code                                            ec;

    for (auto it = std::filesystem::directory_iterator("/sys/class/drm", ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        const auto NAME = it->path().filename().string();
        if (!isDRMNode(NAME))
            continue;

        std::error_code canonicalEc;
        const auto      DEVICE = std::filesystem::canonical(it->path() / "device", canonicalEc);
        if (canonicalEc)
            continue;

        nodesByDevice[DEVICE].emplace_back(NAME);
    }

    std::vector<std::string> devices;

    for (auto& [device, nodes] : nodesByDevice) {
        std::ranges::sort(nodes);

        std::string id = "?";

        if (std::error_code existsEc; std::filesystem::exists(device / "vendor", existsEc))
            id = std::format("{}:{}/{}:{}", sysfsHex(device / "vendor"), sysfsHex(device / "device"), sysfsHex(device / "subsystem_vendor"), sysfsHex(device / "subsystem_device"));
        else if (const auto COMPATIBLE = NFsUtils::readFileAsString(device / "of_node" / "compatible"); COMPATIBLE)
            id = std::format("of:{}", COMPATIBLE->substr(0, COMPATIBLE->find('\0')));

        devices.emplace_back(std::format("{}@{}", id, join(nodes, ",")));
    }

    return joinTagged("PCI:", devices);
}
#endif

static std::string lineKernel() {
    utsname info = {};
    uname(&info);

    std::string compiler = "?";
#if defined(__clang__)
    compiler = std::format("clang{}.{}", __clang_major__, __clang_minor__);
#elif defined(__GNUC__)
    compiler = std::format("gcc{}.{}", __GNUC__, __GNUC_MINOR__);
#endif

    std::string libc = "?";
#ifdef __GLIBC__
    libc = std::format("g{}", gnu_get_libc_version());
#endif

    std::string cxx = "?";
#if defined(_GLIBCXX_RELEASE)
    cxx = std::format("gstd{}", _GLIBCXX_RELEASE);
#elif defined(_LIBCPP_VERSION)
    cxx = std::format("lcxx{}", _LIBCPP_VERSION);
#endif

    bool optimized = false;
#ifdef __OPTIMIZE__
    optimized = true;
#endif

    const auto TAINT = parseNumber<uint64_t>(firstLine("/proc/sys/kernel/tainted"));

    return std::format("K:{}/{}/{} kv:{} T:{} cc:{} lc:{} cxx:{} O{}", info.sysname, info.release, info.machine, noSpaces(info.version),
                       TAINT ? std::format("0x{:x}", *TAINT) : "?", compiler, libc, cxx, yn(optimized));
}

static std::string lineOS() {
    auto data = NFsUtils::readFileAsString("/etc/os-release");
    if (!data)
        data = NFsUtils::readFileAsString("/usr/lib/os-release");

    if (!data)
        return "OS:?";

    const auto field = [&data](std::string_view key) -> std::string {
        std::istringstream stream(*data);
        std::string        line;
        const auto         PREFIX = std::format("{}=", key);

        while (std::getline(stream, line)) {
            if (line.starts_with(PREFIX))
                return noSpaces(stripQuotes(line.substr(PREFIX.size())));
        }

        return "-";
    };

    return std::format("OS:{}/{}/{}/{}", field("ID"), field("VERSION_ID"), field("BUILD_ID"), field("VARIANT_ID"));
}

static std::string lineHardware() {
    std::string cpu = "?";

    if (const auto INFO = NFsUtils::readFileAsString("/proc/cpuinfo"); INFO)
        cpu = procField(*INFO, "model name").or_else([&] { return procField(*INFO, "Hardware"); }).or_else([&] { return procField(*INFO, "Model"); }).value_or("?");

    double ram = 0, swap = 0;

    if (const auto INFO = NFsUtils::readFileAsString("/proc/meminfo"); INFO) {
        constexpr double KIB_IN_GIB = 1024.0 * 1024.0;

        ram  = parseNumber<uint64_t>(procField(*INFO, "MemTotal").value_or("")).value_or(0) / KIB_IN_GIB;
        swap = parseNumber<uint64_t>(procField(*INFO, "SwapTotal").value_or("")).value_or(0) / KIB_IN_GIB;
    }

    return std::format("HW:{} c{} m{:.1f}G s{:.1f}G", cpu, std::thread::hardware_concurrency(), ram, swap);
}

static std::string libVersion(std::string_view tag, std::string_view built, const std::string& pkgconfName) {
    const auto SYSTEM = getSystemLibraryVersion(pkgconfName);

    if (SYSTEM == "unknown" || SYSTEM == built)
        return std::format("{}{}", tag, built);

    return std::format("{}{}>{}", tag, built, SYSTEM);
}

static std::string lineLibraries() {
    return joinTagged("LIB:",
                      {
                          libVersion("wl", WAYLAND_SERVER_BUILD_VERSION, "wayland-server"),
                          libVersion("li", LIBINPUT_BUILD_VERSION, "libinput"),
                          libVersion("drm", LIBDRM_BUILD_VERSION, "libdrm"),
                          libVersion("px", PIXMAN_BUILD_VERSION, "pixman-1"),
                          libVersion("xkb", XKBCOMMON_BUILD_VERSION, "xkbcommon"),
                          libVersion("gbm", GBM_BUILD_VERSION, "gbm"),
                          libVersion("aq", AQUAMARINE_VERSION, "aquamarine"),
                          libVersion("hu", HYPRUTILS_VERSION, "hyprutils"),
                          libVersion("hc", HYPRCURSOR_VERSION, "hyprcursor"),
                          libVersion("hg", HYPRGRAPHICS_VERSION, "hyprgraphics"),
                      });
}

static std::string lineMonitors() {
    if (!State::monitorState())
        return "";

    std::string result;

    for (const auto& m : State::monitorState()->monitors()) {
        if (!m->m_output)
            continue;

        const auto& STATE = m->m_output->state->state();

        if (!result.empty())
            result += "\n";

        const auto& EDID = m->m_output->parsedEDID;

        result += std::format("M{}:{} [{}/{}] {}x{}@{:.2f} s{} t{} {} 10{} V(c{}a{}) H(c{}a{}) E(h{}c{}b{}) cm:{} br{} TR{} DS{} HC{} EX{} MG{} mir:{} dp{} en{} nd{} be:{}",
                              m->m_id,
                              m->m_name,
                              noSpaces(m->m_output->make),
                              noSpaces(m->m_output->model),
                              sc<int>(m->m_pixelSize.x),
                              sc<int>(m->m_pixelSize.y),
                              m->m_refreshRate,
                              m->m_scale,
                              sc<int>(m->m_transform),
                              NFormatUtils::drmFormatToString(STATE.drmFormat),
                              yn(m->m_enabled10bit),
                              yn(m->m_output->vrrCapable),
                              yn(STATE.adaptiveSync),
                              yn(m->supportsHDR()),
                              yn(m->inHDR()),
                              yn(EDID.hdrMetadata.has_value()),
                              yn(EDID.chromaticityCoords.has_value()),
                              yn(EDID.supportsBT2020),
                              NCMType::toString(m->m_cmType),
                              m->m_sdrBrightness,
                              yn(m->scanout().activelyTearing()),
                              yn(m->scanout().directScanoutActive()),
                              yn(!m->shouldUseSoftwareCursors()),
                              yn(m->m_output->supportsExplicit),
                              yn(m->isMultiGPU()),
                              m->m_mirrorOf ? std::to_string(m->m_mirrorOf->m_id) : "-",
                              yn(m->m_dpmsStatus),
                              yn(m->m_enabled),
                              yn(m->m_output->nonDesktop),
                              StringUtils::backendStr(m->m_output->getBackend()->type()));
    }

    return result;
}

static std::string lineEnv() {
    std::vector<std::string> vars;

    for (char** env = environ; env && *env; ++env) {
        const std::string_view VAR{*env};
        const auto             NAME = VAR.substr(0, VAR.find('='));

        if (std::ranges::contains(ENV_BLOCKED, NAME) || !startsWithAny(NAME, ENV_PREFIXES))
            continue;

        auto var = sanitizeHome(std::string{VAR});

        if (var.contains(' '))
            var = std::format("{}=\"{}\"", NAME, var.substr(NAME.size() + 1));

        vars.emplace_back(std::move(var));
    }

    std::ranges::sort(vars);

    return joinTagged("ENV:", vars);
}

static std::string lineKernelCmdline() {
    std::vector<std::string> args;

    for (const auto& arg : CVarList(firstLine("/proc/cmdline"), 0, ' ')) {
        if (startsWithAny(arg, KCL_PREFIXES))
            args.emplace_back(arg);
    }

    return joinTagged("KCL:", args);
}

static std::string linePortals() {
    std::map<std::string, int> portals;
    std::error_code            ec;

    for (auto it = std::filesystem::directory_iterator("/proc", ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        if (!isNumber(it->path().filename().string()))
            continue;

        // comm is truncated to 15 chars, and nix wrappers prefix it with a dot
        if (!firstLine(it->path() / "comm").contains("xdg-desktop-po"))
            continue;

        const auto CMDLINE = NFsUtils::readFileAsString(it->path() / "cmdline");
        if (!CMDLINE)
            continue;

        auto name = std::filesystem::path{CMDLINE->substr(0, CMDLINE->find('\0'))}.filename().string();

        if (name.starts_with('.'))
            name = name.substr(1);

        if (name.ends_with("-wrapped"))
            name = name.substr(0, name.size() - 8);

        if (name == "xdg-desktop-portal")
            name = "xdp";
        else if (name.starts_with("xdg-desktop-portal-"))
            name = name.substr(19);

        portals[name]++;
    }

    std::vector<std::string> entries;

    for (const auto& [name, count] : portals) {
        entries.emplace_back(count > 1 ? std::format("{}x{}", name, count) : name);
    }

    return "P:" + join(entries, ",");
}

static std::string optionValue(const Config::SConfigOptionReply& opt) {
    const auto TYPE = std::type_index(*opt.type);

    if (TYPE == typeid(Config::INTEGER))
        return std::to_string(**rc<Config::INTEGER* const*>(opt.dataptr));

    if (TYPE == typeid(Config::BOOL))
        return **rc<Config::BOOL* const*>(opt.dataptr) ? "1" : "0";

    if (TYPE == typeid(Config::FLOAT))
        return std::format("{:.2f}", **rc<Config::FLOAT* const*>(opt.dataptr));

    if (TYPE == typeid(Config::STRING))
        return sanitizeHome(**rc<Config::STRING* const*>(opt.dataptr));

    return "*";
}

static std::string lineOptions() {
    const auto& CFG = Config::mgr();
    if (!CFG)
        return "OPT:?";

    std::vector<std::string> opts;

    for (const auto& v : Config::Values::CONFIG_VALUES) {
        const std::string NAME = v->name();

        if (!startsWithAny(NAME, OPT_PREFIXES))
            continue;

        const auto OPT = CFG->getConfigValue(NAME);

        if (!OPT.dataptr || !OPT.type || !OPT.setByUser || !*OPT.setByUser)
            continue;

        opts.emplace_back(std::format("{}={}", NAME, optionValue(OPT)));
    }

    return joinTagged("OPT:", opts);
}

std::string IPC::Socket1::SystemInfo::getSystemInfo() {
    const auto  LINES = std::to_array<std::string>({
        lineHyprland(),
        lineCommitMessage(),
        lineABI(),
        lineConfig(),
        linePlugins(),
        lineRenderer(),
        lineGPUs(),
        lineDevices(),
        lineKernel(),
        lineOS(),
        lineHardware(),
        lineLibraries(),
        lineMonitors(),
        lineEnv(),
        lineKernelCmdline(),
        linePortals(),
        lineOptions(),
    });

    std::string result;

    for (const auto& l : LINES) {
        if (l.empty())
            continue;

        result += l;
        result += "\n";
    }

    return result;
}
