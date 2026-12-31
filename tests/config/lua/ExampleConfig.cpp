#include <Compositor.hpp>
#include <animation/AnimationManager.hpp>
#include <config/ConfigValue.hpp>
#include <config/lua/ConfigManager.hpp>
#include <config/lua/DefaultConfig.hpp>
#include <config/shared/animation/AnimationTree.hpp>
#include <config/shared/inotify/ConfigWatcher.hpp>
#include <config/supplementary/jeremy/Jeremy.hpp>
#include <config/values/ConfigValues.hpp>
#include <errorOverlay/Overlay.hpp>
#include <event/EventBus.hpp>
#include <keybinds/Manager.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

// the example config sets these via hl.env
static constexpr std::array ENV_TOUCHED = {"XCURSOR_SIZE", "HYPRCURSOR_SIZE"};

class CExampleConfigTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_dir = std::filesystem::temp_directory_path() / std::format("hyprland-example-config-{}", std::chrono::steady_clock::now().time_since_epoch().count());
        std::filesystem::create_directories(m_dir);

        for (size_t i = 0; i < ENV_TOUCHED.size(); ++i) {
            if (const auto VAL = std::getenv(ENV_TOUCHED[i]); VAL)
                m_previousEnv[i] = VAL;
        }

        m_previousCompositor = std::move(Core::compositor());
        m_previousEventBus   = std::move(Event::bus());
        m_previousConfig     = std::move(Config::mgr());
        m_previousWatcher    = std::move(Config::watcher());
        m_previousAnimations = std::move(Animation::mgr());
        m_previousTree       = std::move(Config::animationTree());
        m_previousKeybinds   = std::move(Keybinds::mgr());

        Event::bus()            = makeUnique<Event::CEventBus>();
        Core::compositor()      = makeUnique<Core::CCompositor>(true);
        Keybinds::mgr()         = makeUnique<Keybinds::CKeybindManager>();
        Config::watcher()       = makeUnique<Config::CConfigWatcher>();
        Animation::mgr()        = makeUnique<Animation::CHyprAnimationManager>();
        Config::animationTree() = makeUnique<Config::CAnimationTreeController>();

        // config reloads poke the overlay, and its ctor needs the animation tree
        m_previousOverlay       = std::move(ErrorOverlay::overlay());
        ErrorOverlay::overlay() = makeUnique<ErrorOverlay::COverlay>();
    }

    void TearDown() override {
        ErrorOverlay::overlay().reset();
        Config::mgr().reset();
        Keybinds::mgr().reset();
        Animation::mgr().reset();
        Config::animationTree().reset();
        Config::watcher().reset();
        Core::compositor().reset();
        Event::bus().reset();

        ErrorOverlay::overlay() = std::move(m_previousOverlay);
        Keybinds::mgr()         = std::move(m_previousKeybinds);
        Animation::mgr()        = std::move(m_previousAnimations);
        Config::animationTree() = std::move(m_previousTree);
        Config::mgr()           = std::move(m_previousConfig);
        Config::watcher()       = std::move(m_previousWatcher);
        if (Config::mgr())
            CConfigValueBase::flushCaches();
        Core::compositor() = std::move(m_previousCompositor);
        Event::bus()       = std::move(m_previousEventBus);
        Config::Supplementary::Jeremy::flushCachedCfgPath();

        for (size_t i = 0; i < ENV_TOUCHED.size(); ++i) {
            if (m_previousEnv[i])
                setenv(ENV_TOUCHED[i], m_previousEnv[i]->c_str(), 1);
            else
                unsetenv(ENV_TOUCHED[i]);
        }

        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }

    // points a fresh config manager at path, like --verify-config does
    void useConfig(const std::filesystem::path& path) {
        Core::compositor()->m_explicitConfigPath = path.string();
        Config::Supplementary::Jeremy::flushCachedCfgPath();
        Config::mgr() = makeUnique<Config::Lua::CConfigManager>();
        CConfigValueBase::flushCaches();
    }

    void expectParsesCleanly(const std::filesystem::path& path) {
        useConfig(path);
        Config::mgr()->init();

        EXPECT_TRUE(Config::mgr()->configVerifPassed()) << Config::mgr()->verify();
        EXPECT_EQ(Config::mgr()->verify(), "config ok");
    }

    static std::string readFile(const std::filesystem::path& path) {
        std::ifstream     ifs(path);
        std::stringstream ss;
        ss << ifs.rdbuf();
        return ss.str();
    }

    std::filesystem::path                                      m_dir;
    std::array<std::optional<std::string>, ENV_TOUCHED.size()> m_previousEnv;

    UP<Core::CCompositor>                                      m_previousCompositor;
    UP<Event::CEventBus>                                       m_previousEventBus;
    UP<Config::IConfigManager>                                 m_previousConfig;
    UP<Config::CConfigWatcher>                                 m_previousWatcher;
    UP<Animation::CHyprAnimationManager>                       m_previousAnimations;
    UP<Config::CAnimationTreeController>                       m_previousTree;
    UP<Keybinds::CKeybindManager>                              m_previousKeybinds;
    UP<ErrorOverlay::COverlay>                                 m_previousOverlay;
};

TEST_F(CExampleConfigTest, embeddedExampleParsesCleanly) {
    const auto PATH = m_dir / "hyprland.lua";
    std::ofstream(PATH) << EXAMPLE_CONFIG_LUA;

    expectParsesCleanly(PATH);
}

TEST_F(CExampleConfigTest, safeModeReplacementTargetExists) {
    // if this fails, the example was reformatted and the safe mode launcher swap silently does nothing
    EXPECT_TRUE(EXAMPLE_CONFIG_LUA.contains(SAFE_MODE_MENU_FROM));
}

TEST_F(CExampleConfigTest, generatedDefaultConfigParses) {
    const auto PATH = m_dir / "generated.lua";
    useConfig(PATH);
    ASSERT_TRUE(Config::mgr()->generateDefaultConfig(PATH, false));

    const auto CONTENT = readFile(PATH);
    EXPECT_TRUE(CONTENT.starts_with(AUTOGENERATED_PREFIX_LUA));
    EXPECT_TRUE(CONTENT.contains(SAFE_MODE_MENU_FROM));

    expectParsesCleanly(PATH);
}

TEST_F(CExampleConfigTest, evalKeepsConfigErrors) {
    const auto PATH = m_dir / "hyprland.lua";
    std::ofstream(PATH) << R"(hl.device({ name = "test", config_bogus = 1 }))";

    useConfig(PATH);
    Config::mgr()->init();

    const auto CONFIG_ERRORS = Config::mgr()->getErrors();
    ASSERT_TRUE(CONFIG_ERRORS.contains("config_bogus"));

    auto* const LUA = dc<Config::Lua::CConfigManager*>(Config::mgr().get());
    ASSERT_NE(LUA, nullptr);

    const auto EVAL_RESULT = LUA->eval(R"(hl.device({ name = "test", eval_bogus = 1 }))");
    ASSERT_TRUE(EVAL_RESULT.has_value());
    EXPECT_TRUE(EVAL_RESULT->contains("eval_bogus"));

    EXPECT_EQ(Config::mgr()->getErrors(), CONFIG_ERRORS);
}

TEST_F(CExampleConfigTest, deviceAcceptsEveryDeviceValue) {
    std::string config;
    for (const auto& name : Config::Values::CONFIG_DEVICE_VALUE_NAMES) {
        auto field = name.substr(name.find_last_of(':') + 1);
        std::ranges::replace(field, '-', '_');
        config += std::format("hl.device({{ name = \"test\", {} = 0 }})\n", field);
    }

    const auto PATH = m_dir / "hyprland.lua";
    std::ofstream(PATH) << config;

    useConfig(PATH);
    Config::mgr()->init();

    EXPECT_FALSE(Config::mgr()->getErrors().contains("unknown field")) << Config::mgr()->getErrors();
}

TEST_F(CExampleConfigTest, generatedSafeModeConfigParses) {
    const auto PATH = m_dir / "recovery.lua";
    useConfig(PATH);
    ASSERT_TRUE(Config::mgr()->generateDefaultConfig(PATH, true));

    const auto CONTENT = readFile(PATH);
    EXPECT_FALSE(CONTENT.contains("autogenerated = true"));
    EXPECT_FALSE(CONTENT.contains(SAFE_MODE_MENU_FROM));
    EXPECT_TRUE(CONTENT.contains(SAFE_MODE_MENU_TO));

    expectParsesCleanly(PATH);
}
