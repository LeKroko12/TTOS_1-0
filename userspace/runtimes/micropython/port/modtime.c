/* TTOS 1.0 - MicroPython module `time` (spec rev 4 §7.7) */

#include <stdint.h>
#include "ttos.h"

#include "py/mphal.h"
#include "py/obj.h"
#include "py/runtime.h"

static mp_obj_t mod_time_time(void) {
    int64_t t = ttos_time();
    if (t < 0) {
        mp_ttos_raise_oserror(t);
    }
    return mp_obj_new_int_from_ll(t);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_time_obj, mod_time_time);

static mp_obj_t mod_time_ticks_ms(void) {
    return mp_obj_new_int_from_ull(ttos_uptime_ms());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_ticks_ms_obj, mod_time_ticks_ms);

static mp_obj_t mod_time_ticks_diff(mp_obj_t a_obj, mp_obj_t b_obj) {
    mp_int_t a = mp_obj_get_int(a_obj);
    mp_int_t b = mp_obj_get_int(b_obj);
    return mp_obj_new_int(a - b);
}
static MP_DEFINE_CONST_FUN_OBJ_2(mod_time_ticks_diff_obj, mod_time_ticks_diff);

static mp_obj_t mod_time_sleep(mp_obj_t secs_obj) {
    double s = mp_obj_get_float(secs_obj);
    if (s <= 0.0) {
        return mp_const_none;
    }
    double ms_f = s * 1000.0;
    uint64_t ms = (ms_f >= 1e15) ? 3600000ULL : (uint64_t)(ms_f + 0.5);
    mp_hal_delay_ms((mp_uint_t)ms);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_time_sleep_obj, mod_time_sleep);

static mp_obj_t mod_time_sleep_ms(mp_obj_t ms_obj) {
    mp_int_t ms = mp_obj_get_int(ms_obj);
    if (ms > 0) {
        mp_hal_delay_ms((mp_uint_t)ms);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_time_sleep_ms_obj, mod_time_sleep_ms);

/* H. Hinnant's civil_from_days: proleptic Gregorian calendar from days since 1970-01-01. */
static void civil_from_days(int64_t z, int64_t *out_y, unsigned *out_m, unsigned *out_d, unsigned *out_yday) {
    int64_t z_shifted = z + 719468;
    int64_t era = (z_shifted >= 0 ? z_shifted : z_shifted - 146096) / 146097;
    unsigned doe = (unsigned)(z_shifted - era * 146097);                  /* [0, 146096] */
    unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u; /* [0, 399] */
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);            /* [0, 365], Mar 1 = 0 */
    unsigned mp = (5u * doy + 2u) / 153u;                                 /* [0, 11] */
    unsigned d = doy - (153u * mp + 2u) / 5u + 1u;                        /* [1, 31] */
    unsigned m = (mp < 10u) ? (mp + 3u) : (mp - 9u);                      /* [1, 12] */
    y += (m <= 2u) ? 1 : 0;

    int leap = ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0));
    unsigned yday;
    if (m >= 3u) {
        yday = doy + (leap ? 60u : 59u) + 1u;
    } else if (m == 1u) {
        yday = d;
    } else {
        yday = 31u + d;
    }

    *out_y = y;
    *out_m = m;
    *out_d = d;
    *out_yday = yday;
}

static mp_obj_t mod_time_localtime(size_t n_args, const mp_obj_t *args) {
    int64_t secs;
    if (n_args == 0 || args[0] == mp_const_none) {
        secs = ttos_time();
        if (secs < 0) {
            mp_ttos_raise_oserror(secs);
        }
    } else {
        secs = (int64_t)mp_obj_get_int(args[0]);
    }

    int64_t days = secs / 86400;
    int64_t rem = secs % 86400;
    if (rem < 0) {
        rem += 86400;
        --days;
    }

    unsigned hour = (unsigned)(rem / 3600);
    unsigned minute = (unsigned)((rem % 3600) / 60);
    unsigned second = (unsigned)(rem % 60);

    int64_t year = 1970;
    unsigned month = 1, mday = 1, yday = 1;
    civil_from_days(days, &year, &month, &mday, &yday);

    /* 1970-01-01 was Thursday (weekday = 3, where 0 = Monday .. 6 = Sunday). */
    int64_t wday = (days + 3) % 7;
    if (wday < 0) {
        wday += 7;
    }

    mp_obj_t tuple[8] = {
        mp_obj_new_int_from_ll(year),
        mp_obj_new_int_from_uint(month),
        mp_obj_new_int_from_uint(mday),
        mp_obj_new_int_from_uint(hour),
        mp_obj_new_int_from_uint(minute),
        mp_obj_new_int_from_uint(second),
        mp_obj_new_int_from_ll(wday),
        mp_obj_new_int_from_uint(yday),
    };
    return mp_obj_new_tuple(8, tuple);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mod_time_localtime_obj, 0, 1, mod_time_localtime);

static const mp_rom_map_elem_t mp_module_time_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__),  MP_ROM_QSTR(MP_QSTR_time) },
    { MP_ROM_QSTR(MP_QSTR_time),      MP_ROM_PTR(&mod_time_time_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_ms),  MP_ROM_PTR(&mod_time_ticks_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_diff),MP_ROM_PTR(&mod_time_ticks_diff_obj) },
    { MP_ROM_QSTR(MP_QSTR_sleep),     MP_ROM_PTR(&mod_time_sleep_obj) },
    { MP_ROM_QSTR(MP_QSTR_sleep_ms),  MP_ROM_PTR(&mod_time_sleep_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_localtime), MP_ROM_PTR(&mod_time_localtime_obj) },
};
static MP_DEFINE_CONST_DICT(mp_module_time_globals, mp_module_time_globals_table);

const mp_obj_module_t mp_module_time = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_module_time_globals,
};

MP_REGISTER_MODULE(MP_QSTR_time, mp_module_time);
