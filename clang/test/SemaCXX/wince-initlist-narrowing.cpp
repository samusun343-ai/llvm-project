// Windows CE defaults -fms-extensions on (driver) for the MS syntax
// surface without an MSVC compatibility version, but list-init
// narrowing stays ill-formed there, as on windows-msvc, so that
// narrowing-detection SFINAE works.
//
// RUN: %clang_cc1 -triple armv5te-unknown-wince -fsyntax-only -verify %s -fms-extensions -std=c++11
// RUN: %clang_cc1 -triple armv5te-unknown-wince-msvc -fsyntax-only -verify %s -fms-extensions -std=c++11

char c{32768}; // expected-error {{constant expression evaluates to 32768 which cannot be narrowed to type 'char'}} expected-note {{silence}}

struct TrueT { static constexpr bool value = true; };
struct FalseT { static constexpr bool value = false; };
template <typename To, typename From>
constexpr auto is_non_narrowing(From a) -> decltype(To{a}, TrueT()) {
  return {};
}
template <typename To>
constexpr auto is_non_narrowing(...) -> FalseT {
  return {};
}
static_assert(!decltype(is_non_narrowing<char>(32768))::value,
              "narrowing SFINAE");
static_assert(decltype(is_non_narrowing<int>(42))::value,
              "non-narrowing SFINAE");
