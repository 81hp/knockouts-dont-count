// Offline checks of rules.hpp: plain main(), no game, no VISE.
#include "../src/rules.hpp"

#include <cstdio>

static int g_fail = 0;
#define CHECK(x)                                                                 \
    do {                                                                         \
        if (!(x)) {                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #x);                     \
            ++g_fail;                                                            \
        }                                                                        \
    } while (0)

int main()
{
    using namespace kdc;
    const uint64_t lo = 0x16A53233E1BCE964ull, hi = 0x0002034C6B2BA80Aull; // a handle as the game sends it

    // Held back: only the knockout event, Jason or Lucia, with a target, switch on.
    CHECK(is_block_candidate(true, kKeyJason, 0x5ADDCB2Cu, lo, hi));
    CHECK(is_block_candidate(true, kKeyLucia, 0x5ADDCB2Cu, lo, hi));
    CHECK(!is_block_candidate(false, kKeyJason, 0x5ADDCB2Cu, lo, hi)); // switch off
    CHECK(!is_block_candidate(true, 0x12345678u, 0x5ADDCB2Cu, lo, hi)); // not Jason or Lucia
    CHECK(!is_block_candidate(true, kKeyJason, 0x5ADDCB2Cu, 0, 0));     // no target
    CHECK(is_block_candidate(true, kKeyJason, 0x5ADDCB2Cu, 0, hi));     // either half set is a target
    // Other events seen in play keep counting. 0x09600885 is the assault/hit event for a target that is NOT
    // knocked out (in game the targets stayed standing, knocked_out=0), so it is deliberately not held.
    // The rest are kills, a car hit, wounds and other events.
    const uint32_t keep[] = {0x09600885u, 0x0D0384D7u, 0x2EA3ED76u, 0x483D975Du, 0xAF7986DDu, 0xB3D93F4Fu,
                             0xC6FEA139u, 0xD4FF1908u, 0x28F93EFBu, 0xC5ABFF9Cu, 0x46A1FB50u, 0xCE04A112u,
                             0x866E1BCFu, 0x016BFAD6u, 0x2F077E18u, 0xFFF61F9Fu, 0xC0A522F6u, 0x5139FDBEu};
    for (const uint32_t e : keep)
        CHECK(!is_block_candidate(true, kKeyJason, e, lo, hi));

    // Tick decision: block only a target that surely exists and is surely alive and not dying.
    CHECK(should_block(1, 0, 0));
    CHECK(!should_block(1, 1, 1));   // dead
    CHECK(!should_block(1, 0, 1));   // dying
    CHECK(!should_block(0, -1, -1)); // gone
    CHECK(!should_block(-1, -1, -1));
    CHECK(!should_block(1, -1, 0));  // a native did not answer
    CHECK(!should_block(1, 0, -1));

    // ini value
    CHECK(parse_switch("true", false));
    CHECK(!parse_switch("false", true));
    CHECK(!parse_switch(" False ; comment", true));
    CHECK(!parse_switch("0", true));
    CHECK(!parse_switch("off\r", true));
    CHECK(parse_switch("ON", false));
    CHECK(parse_switch("", true));      // empty -> default
    CHECK(parse_switch("maybe", true)); // typo -> default
    CHECK(!parse_switch("", false));

    // ini file text
    CHECK(ini_switch("", "enabled", true));
    CHECK(!ini_switch("[knockouts_dont_count]\r\nenabled = false\r\n", "enabled", true));
    CHECK(!ini_switch("  Enabled=OFF", "enabled", true));
    CHECK(ini_switch("; enabled = false\nenabled = true\n", "enabled", false)); // a comment line is not the key
    CHECK(ini_switch("enabled_log = false\n", "enabled", true));                  // another key
    CHECK(ini_switch("enabled false\n", "enabled", true));                        // no '='
    CHECK(ini_switch("enabled = typo\n", "enabled", true));
    CHECK(!ini_switch("x = 1\nenabled = no", "enabled", true)); // last line without a line break
    CHECK(ini_switch("enab", "enabled", true));                  // shorter than the key

    // retry schedule: 2, 4, 8, 16, 30, 30
    double w = kRetryFirstS;
    const double want[] = {4.0, 8.0, 16.0, 30.0, 30.0};
    for (const double x : want) {
        w = next_retry_wait(w);
        CHECK(w == x);
    }
    CHECK(kLateMs == 10000ull);

    std::printf(g_fail ? "%d check(s) failed\n" : "all rules checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
