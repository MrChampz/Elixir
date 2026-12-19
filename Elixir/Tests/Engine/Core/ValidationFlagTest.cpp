#include <gtest/gtest.h>

#include <Engine/Core/ValidationFlag.h>

using namespace Elixir;

TEST(ValidationFlagTest, StartsEnabledOnlyInDebug)
{
    const ValidationFlag flag("Test.Default");

#ifdef EE_DEBUG
    EXPECT_TRUE(flag.IsEnabled());
#else
    EXPECT_FALSE(flag.IsEnabled());
#endif
}

TEST(ValidationFlagTest, ChangesStateExceptInDist)
{
    ValidationFlag flag("Test.State");

    flag.Enable();
#ifdef EE_DIST
    EXPECT_FALSE(flag.IsEnabled());
#else
    EXPECT_TRUE(flag.IsEnabled());
#endif

    flag.Disable();
    EXPECT_FALSE(flag.IsEnabled());
}

TEST(ValidationFlagTest, FindsFlagsByNameWhileTheyExist)
{
    {
        ValidationFlag first("Test.First");
        ValidationFlag second("Test.Second");

        EXPECT_EQ(ValidationFlag::Find("Test.First"), &first);
        EXPECT_EQ(ValidationFlag::Find("Test.Second"), &second);
        EXPECT_EQ(ValidationFlag::Find("Test"), nullptr);
    }

    EXPECT_EQ(ValidationFlag::Find("Test.First"), nullptr);
    EXPECT_EQ(ValidationFlag::Find("Test.Second"), nullptr);
}

TEST(ValidationFlagTest, KeepsFlagsIndependent)
{
    ValidationFlag first("Test.First");
    ValidationFlag second("Test.Second");
    first.Disable();
    second.Disable();

    first.Enable();
    EXPECT_FALSE(second.IsEnabled());
}
