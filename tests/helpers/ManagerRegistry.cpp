#include <helpers/memory/ManagerRegistry.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

static std::vector<std::string> events;

template <const char* NAME, typename... Deps>
class CFakeManager : public Core::Manager<Deps...> {
  public:
    CFakeManager() {
        events.emplace_back(std::string{"create "} + NAME);
    }

    ~CFakeManager() {
        events.emplace_back(std::string{"destroy "} + NAME);
    }
};

static constexpr char NAME_A[] = "a";
static constexpr char NAME_B[] = "b";
static constexpr char NAME_C[] = "c";
static constexpr char NAME_D[] = "d";

class CManagerA;
class CManagerB;
class CManagerC;

class CManagerA : public CFakeManager<NAME_A> {};
class CManagerB : public CFakeManager<NAME_B, CManagerA> {};
class CManagerC : public CFakeManager<NAME_C, CManagerB, CManagerA> {};

// lives in a later stage and depends on one from the earlier stage
class CManagerD : public CFakeManager<NAME_D, CManagerB> {
  public:
    void postInit() {
        events.emplace_back("postInit d");
    }
};

static UP<CManagerA>& managerA() {
    static UP<CManagerA> p;
    return p;
}

static UP<CManagerB>& managerB() {
    static UP<CManagerB> p;
    return p;
}

static UP<CManagerC>& managerC() {
    static UP<CManagerC> p;
    return p;
}

static UP<CManagerD>& managerD() {
    static UP<CManagerD> p;
    return p;
}

// listed in reverse on purpose, the order has to come from the dependencies
using FirstStage  = Core::CManagerStage<Core::SEmptyManagerStage, Core::SManaged<&managerC>, Core::SManaged<&managerB>, Core::SManaged<&managerA>>;
using SecondStage = Core::CManagerStage<FirstStage, Core::SManaged<&managerD>>;

static_assert(FirstStage::ORDER == std::array<size_t, 3>{2, 1, 0});

class CManagerRegistryTest : public ::testing::Test {
  protected:
    void SetUp() override {
        events.clear();
    }

    void TearDown() override {
        SecondStage::destroyAll();
        FirstStage::destroyAll();
    }
};

TEST_F(CManagerRegistryTest, createsInDependencyOrderAndDestroysInReverse) {
    FirstStage::createAll();
    SecondStage::createAll();
    SecondStage::destroyAll();
    FirstStage::destroyAll();

    const std::vector<std::string> EXPECTED = {
        "create a", "create b", "create c", "create d", "postInit d", "destroy d", "destroy c", "destroy b", "destroy a",
    };

    EXPECT_EQ(events, EXPECTED);
}

TEST_F(CManagerRegistryTest, createWithDepsCreatesOnlyTheNeededManagersAcrossStages) {
    SecondStage::createWithDeps<CManagerD>();

    const std::vector<std::string> EXPECTED = {"create a", "create b", "create d", "postInit d"};

    EXPECT_EQ(events, EXPECTED);
    EXPECT_FALSE(managerC());
}

TEST_F(CManagerRegistryTest, createSkipsExistingManagers) {
    FirstStage::createWithDeps<CManagerB>();
    events.clear();

    FirstStage::createAll();

    const std::vector<std::string> EXPECTED = {"create c"};

    EXPECT_EQ(events, EXPECTED);
}
