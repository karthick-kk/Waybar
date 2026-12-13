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

#include <json/json.h>
using waybar::modules::selectProfileArn;

static Json::Value twoProfiles() {
  Json::Value arr(Json::arrayValue);
  Json::Value a(Json::objectValue);
  a["profileName"] = "BCSS-PDU-CNS-MCPUserON";
  a["arn"] = "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU";
  Json::Value b(Json::objectValue);
  b["profileName"] = "Ericsson-Global";
  b["arn"] = "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN";
  arr.append(a);
  arr.append(b);
  return arr;
}

TEST_CASE("select: active ARN wins over list order", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "",
                            std::make_optional(std::make_pair(
                                std::string("Ericsson-Global"),
                                std::string("arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN"))));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("select: active name matches when ARN absent from list", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "",
                            std::make_optional(std::make_pair(std::string("Ericsson-Global"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("select: override by name wins over active", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "BCSS-PDU-CNS-MCPUserON",
                            std::make_optional(std::make_pair(std::string("Ericsson-Global"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU");
}

TEST_CASE("select: override by ARN wins over active", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(),
                            "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU",
                            std::nullopt);
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU");
}

TEST_CASE("select: unmatched override falls through to active", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "NoSuchProfile",
                            std::make_optional(std::make_pair(std::string("Ericsson-Global"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("select: no override, no active falls back to first", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "", std::nullopt);
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU");
}

TEST_CASE("select: single-profile list returns that profile for any active", "[kiro][select]") {
  Json::Value arr(Json::arrayValue);
  Json::Value only(Json::objectValue);
  only["profileName"] = "Solo";
  only["arn"] = "arn:aws:codewhisperer:eu-central-1:1:profile/SOLO";
  arr.append(only);
  auto r = selectProfileArn(arr, "",
                            std::make_optional(std::make_pair(std::string("Other"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:1:profile/SOLO");
}

TEST_CASE("select: empty profile list yields nullopt", "[kiro][select]") {
  CHECK_FALSE(selectProfileArn(Json::Value(Json::arrayValue), "", std::nullopt).has_value());
}

TEST_CASE("select: active ARN not in list, active name in list matches by name", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "",
                            std::make_optional(std::make_pair(
                                std::string("Ericsson-Global"),
                                std::string("arn:aws:codewhisperer:eu-central-1:999:profile/OTHER"))));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}
