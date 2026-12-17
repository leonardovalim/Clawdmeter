#include <unity.h>
#include <string.h>
#include "reset_fmt.h"


// usage_rate.cpp entra no mesmo build nativo e referencia millis().
unsigned long millis() { return 0; }

void setUp() {}
void tearDown() {}

static long at(int y, int mo, int d, int h, int mi) {
    // dias desde 1970-01-01 (algoritmo civil), sem depender de timegm/TZ
    y -= mo <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + (long)doe - 719468;
    return days * 86400L + h * 3600L + mi * 60L;
}

void test_same_day_24h() {
    char b[24];
    long now = at(2026, 12, 16, 14, 18);                  // quarta 14:18
    TEST_ASSERT_TRUE(format_reset_at(112, now, 24, b, sizeof b));   // +1h52 = 16:10
    TEST_ASSERT_EQUAL_STRING("Resets 16:10", b);
}

void test_same_day_12h() {
    char b[24];
    long now = at(2026, 12, 16, 14, 18);
    TEST_ASSERT_TRUE(format_reset_at(112, now, 12, b, sizeof b));
    TEST_ASSERT_EQUAL_STRING("Resets 4:10 PM", b);
}

void test_next_day_shows_weekday() {
    char b[24];
    long now = at(2026, 12, 16, 23, 0);                   // quarta 23:00
    TEST_ASSERT_TRUE(format_reset_at(180, now, 24, b, sizeof b));   // quinta 02:00
    TEST_ASSERT_EQUAL_STRING("Resets Thu 02:00", b);
}

void test_limit_at() {
    char b[24];
    long now = at(2026, 12, 16, 14, 18);
    TEST_ASSERT_TRUE(format_limit_at(25, now, 24, b, sizeof b));    // 14:43
    TEST_ASSERT_EQUAL_STRING("Limit ~14:43", b);
    TEST_ASSERT_TRUE(format_limit_at(25, now, 12, b, sizeof b));
    TEST_ASSERT_EQUAL_STRING("Limit ~2:43 PM", b);
    TEST_ASSERT_FALSE(format_limit_at(-1, now, 24, b, sizeof b));
    TEST_ASSERT_FALSE(format_limit_at(25, 0, 24, b, sizeof b));
}

void test_weekly_several_days() {
    char b[24];
    long now = at(2026, 12, 16, 14, 18);
    TEST_ASSERT_TRUE(format_reset_at(8822, now, 24, b, sizeof b));  // +6d3h02 = terça 17:20
    TEST_ASSERT_EQUAL_STRING("Resets Tue 17:20", b);
}

void test_midnight_12h() {
    char b[24];
    long now = at(2026, 12, 16, 22, 0);
    TEST_ASSERT_TRUE(format_reset_at(120, now, 12, b, sizeof b));   // quinta 00:00
    TEST_ASSERT_EQUAL_STRING("Resets Thu 12:00 AM", b);
}

void test_falls_back_without_clock_or_reset() {
    char b[24] = "x";
    TEST_ASSERT_FALSE(format_reset_at(112, 0, 24, b, sizeof b));    // sem hora
    TEST_ASSERT_FALSE(format_reset_at(-1, at(2026, 12, 16, 14, 0), 24, b, sizeof b));
    TEST_ASSERT_EQUAL_STRING("x", b);                               // não mexe no buffer
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_same_day_24h);
    RUN_TEST(test_same_day_12h);
    RUN_TEST(test_next_day_shows_weekday);
    RUN_TEST(test_weekly_several_days);
    RUN_TEST(test_midnight_12h);
    RUN_TEST(test_limit_at);
    RUN_TEST(test_falls_back_without_clock_or_reset);
    return UNITY_END();
}
