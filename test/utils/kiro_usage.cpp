#include "../kiro_usage_internal.hpp"

#if __has_include(<catch2/catch_test_macros.hpp>)
#include <catch2/catch_test_macros.hpp>
#else
#include <catch2/catch.hpp>
#endif

using waybar::modules::parseWhoamiOutput;

TEST_CASE("whoami: parses the profile ARN from the real output shape", "[kiro][whoami]") {
  const std::string out =
      R"({"accountType":"IamIdentityCenter","region":"eu-west-1","email":"k@ericsson.com"}

Profile:
Ericsson-Global
arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN
)";
  auto arn = parseWhoamiOutput(out);
  REQUIRE(arn.has_value());
  CHECK(*arn == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("whoami: no Profile block yields nullopt", "[kiro][whoami]") {
  CHECK_FALSE(parseWhoamiOutput(R"({"accountType":"IamIdentityCenter"})").has_value());
}

TEST_CASE("whoami: Profile block without an arn line yields nullopt", "[kiro][whoami]") {
  CHECK_FALSE(parseWhoamiOutput("Profile:\nEricsson-Global\n").has_value());
}

TEST_CASE("whoami: empty/garbage output yields nullopt", "[kiro][whoami]") {
  CHECK_FALSE(parseWhoamiOutput("").has_value());
  CHECK_FALSE(parseWhoamiOutput("not json\nnot a profile\n").has_value());
}