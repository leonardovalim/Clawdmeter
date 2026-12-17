#include "limit_alert.h"

void limit_alert_reset(LimitAlertState* st) {
    st->fired = false;
    st->active = false;
}

int limit_alert_eval(const LimitAlertInput& in, LimitAlertState* st, bool* just_fired) {
    *just_fired = false;
    const bool eligible =
        in.pct >= LIMIT_ALERT_MIN_PCT && in.pct < 100.0f &&
        in.rate_per_hour >= LIMIT_ALERT_MIN_RATE &&
        in.reset_mins >= 0 && in.data_age_s < LIMIT_ALERT_MAX_DATA_AGE_S;
    if (!eligible) { st->active = false; return -1; }

    const int mins = (int)((100.0f - in.pct) / in.rate_per_hour * 60.0f + 0.5f);
    const int bound = st->active ? LIMIT_ALERT_CLEAR_MINS : LIMIT_ALERT_LEAD_MINS;
    if (mins > bound || mins >= in.reset_mins) { st->active = false; return -1; }

    st->active = true;
    if (!st->fired) { st->fired = true; *just_fired = true; }
    return mins;
}
