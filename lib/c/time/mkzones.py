#!/usr/bin/env python3
"""Generates zones.h, the built-in time zone table, from compiled tz database
files (public domain, https://www.iana.org/time-zones).

  lib/c/time/mkzones.py [/usr/share/zoneinfo] > lib/c/time/zones.h

The history of a zone since 1970 becomes a list of eras: "from this moment on,
this POSIX TZ rule applies".  An era lasts as long as its rule predicts exactly
the transitions of the database; the last one is the rule for the future.
"""
import datetime
import re
import struct
import sys
from pathlib import Path

EPOCH = datetime.datetime(1970, 1, 1)
FOREVER = 1 << 62

ZONES = """
Africa/Abidjan Africa/Accra Africa/Addis_Ababa Africa/Algiers Africa/Cairo Africa/Casablanca
Africa/Dakar Africa/Dar_es_Salaam Africa/Harare Africa/Johannesburg Africa/Kampala Africa/Khartoum
Africa/Kinshasa Africa/Lagos Africa/Luanda Africa/Maputo Africa/Nairobi Africa/Tripoli Africa/Tunis
Africa/Windhoek
America/Anchorage America/Argentina/Buenos_Aires America/Asuncion America/Bogota America/Boise
America/Caracas America/Chicago America/Chihuahua America/Costa_Rica America/Denver America/Detroit
America/Edmonton America/El_Salvador America/Guatemala America/Guayaquil America/Halifax
America/Havana America/Indiana/Indianapolis America/Jamaica America/Juneau America/La_Paz
America/Lima America/Los_Angeles America/Managua America/Manaus America/Mexico_City
America/Monterrey America/Montevideo America/New_York America/Noronha America/Nuuk America/Panama
America/Phoenix America/Port-au-Prince America/Puerto_Rico America/Regina America/Santiago
America/Santo_Domingo America/Sao_Paulo America/St_Johns America/Tegucigalpa America/Tijuana
America/Toronto America/Vancouver America/Winnipeg
Antarctica/McMurdo
Asia/Almaty Asia/Amman Asia/Ashgabat Asia/Baghdad Asia/Bahrain Asia/Baku Asia/Bangkok Asia/Beirut
Asia/Bishkek Asia/Brunei Asia/Colombo Asia/Damascus Asia/Dhaka Asia/Dubai Asia/Dushanbe Asia/Gaza
Asia/Ho_Chi_Minh Asia/Hong_Kong Asia/Irkutsk Asia/Jakarta Asia/Jerusalem Asia/Kabul Asia/Kamchatka
Asia/Karachi Asia/Kathmandu Asia/Kolkata Asia/Krasnoyarsk Asia/Kuala_Lumpur Asia/Kuwait Asia/Macau
Asia/Magadan Asia/Makassar Asia/Manila Asia/Muscat Asia/Nicosia Asia/Novosibirsk Asia/Omsk
Asia/Phnom_Penh Asia/Pyongyang Asia/Qatar Asia/Riyadh Asia/Seoul Asia/Shanghai Asia/Singapore
Asia/Taipei Asia/Tashkent Asia/Tbilisi Asia/Tehran Asia/Thimphu Asia/Tokyo Asia/Ulaanbaatar
Asia/Urumqi Asia/Vientiane Asia/Vladivostok Asia/Yakutsk Asia/Yangon Asia/Yekaterinburg Asia/Yerevan
Atlantic/Azores Atlantic/Bermuda Atlantic/Canary Atlantic/Cape_Verde Atlantic/Madeira
Atlantic/Reykjavik
Australia/Adelaide Australia/Brisbane Australia/Darwin Australia/Hobart Australia/Lord_Howe
Australia/Melbourne Australia/Perth Australia/Sydney
Europe/Amsterdam Europe/Andorra Europe/Athens Europe/Belgrade Europe/Berlin Europe/Bratislava
Europe/Brussels Europe/Bucharest Europe/Budapest Europe/Chisinau Europe/Copenhagen Europe/Dublin
Europe/Gibraltar Europe/Helsinki Europe/Istanbul Europe/Kaliningrad Europe/Kyiv Europe/Lisbon
Europe/Ljubljana Europe/London Europe/Luxembourg Europe/Madrid Europe/Malta Europe/Minsk
Europe/Monaco Europe/Moscow Europe/Oslo Europe/Paris Europe/Podgorica Europe/Prague Europe/Riga
Europe/Rome Europe/Samara Europe/San_Marino Europe/Sarajevo Europe/Simferopol Europe/Skopje
Europe/Sofia Europe/Stockholm Europe/Tallinn Europe/Tirane Europe/Vaduz Europe/Vatican Europe/Vienna
Europe/Vilnius Europe/Warsaw Europe/Zagreb Europe/Zurich
Indian/Maldives Indian/Mauritius
Pacific/Apia Pacific/Auckland Pacific/Chatham Pacific/Fiji Pacific/Guadalcanal Pacific/Guam
Pacific/Honolulu Pacific/Kiritimati Pacific/Noumea Pacific/Pago_Pago Pacific/Port_Moresby
Pacific/Tahiti Pacific/Tongatapu
UTC
""".split()
ALIASES = """
America/Buenos_Aires=America/Argentina/Buenos_Aires America/Godthab=America/Nuuk
America/Indianapolis=America/Indiana/Indianapolis Asia/Calcutta=Asia/Kolkata
Asia/Istanbul=Europe/Istanbul Asia/Katmandu=Asia/Kathmandu Asia/Rangoon=Asia/Yangon
Asia/Saigon=Asia/Ho_Chi_Minh Asia/Tel_Aviv=Asia/Jerusalem Etc/GMT=UTC Etc/UTC=UTC
Europe/Kiev=Europe/Kyiv GMT=UTC Japan=Asia/Tokyo US/Alaska=America/Anchorage
US/Arizona=America/Phoenix US/Central=America/Chicago US/Eastern=America/New_York
US/Hawaii=Pacific/Honolulu US/Mountain=America/Denver US/Pacific=America/Los_Angeles Universal=UTC
Zulu=UTC
""".split()


def read_tzif(path):
    """Returns [(utc, (offset, is_dst, name))...] from 1970 on, and the footer."""
    data = Path(path).read_bytes()
    header = struct.Struct(">4s1s15x6I")

    def skip(pos, size):
        magic, version, ngmt, nstd, nleap, ntime, ntype, nchar = header.unpack_from(data, pos)
        assert magic == b"TZif" and version >= b"2"
        body = pos + header.size
        end = body + ntime * (size + 1) + ntype * 6 + nchar + nleap * (size + 4) + nstd + ngmt
        return body, end, ntime, ntype, nchar

    _, second, *_ = skip(0, 4)
    pos, end, ntime, ntype, nchar = skip(second, 8)
    times = struct.unpack_from(f">{ntime}q", data, pos)
    index = data[pos + 8 * ntime:pos + 9 * ntime]
    pos += 9 * ntime
    names = data[pos + 6 * ntype:pos + 6 * ntype + nchar]
    types = []
    for i in range(ntype):
        offset, dst, name = struct.unpack_from(">iBB", data, pos + 6 * i)
        types.append((offset, bool(dst), names[name:names.index(b"\0", name)].decode()))
    result = [(0, types[0])]
    for t, i in zip(times, index):
        if t <= 0:
            result[0] = (0, types[i])
        elif types[i] != result[-1][1]:
            result.append((t, types[i]))
    return result, data[end:].strip(b"\n").decode()


def quote(name):
    return name if name.isalpha() else f"<{name}>"


def hms(seconds):
    sign, seconds = "-" if seconds < 0 else "", abs(seconds)
    text = f"{sign}{seconds // 3600}"
    if seconds % 3600:
        text += f":{seconds // 60 % 60:02}"
    return text + (f":{seconds % 60:02}" if seconds % 60 else "")


NAME = r"([A-Za-z]+|<[^>]+>)"
TIME = r"([-+]?\d+(?::\d+)*)"
RULE = re.compile(f"{NAME}{TIME}(?:{NAME}{TIME}?,([^,/]+)(?:/{TIME})?,([^,/]+)(?:/{TIME})?)?$")


def seconds(text):
    sign = -1 if text.startswith("-") else 1
    parts = [int(x) for x in text.lstrip("+-").split(":")] + [0, 0]
    return sign * (parts[0] * 3600 + parts[1] * 60 + parts[2])


class Rule:
    def __init__(self, text):
        self.text = text
        permanent = text.startswith("!")        # our extension: always summer time
        std, off, dst, dst_off, start, start_time, end, end_time = RULE.match(text.lstrip("!")).groups()
        self.std = (-seconds(off), permanent, std.strip("<>"))
        self.dst = None
        if dst:
            offset = -seconds(dst_off) if dst_off else self.std[0] + 3600
            self.dst = (offset, True, dst.strip("<>"))
            self.rules = [(start, seconds(start_time or "2")), (end, seconds(end_time or "2"))]
        self.cache = {}

    @staticmethod
    def day(spec, year):
        if spec[0] == "J":
            n = int(spec[1:])
            leap = year % 4 == 0 and (year % 100 != 0 or year % 400 == 0)
            return datetime.datetime(year, 1, 1) + datetime.timedelta(n - 1 + (leap and n >= 60))
        month, week, weekday = (int(x) for x in spec[1:].split("."))
        first = datetime.datetime(year, month, 1)
        day = first + datetime.timedelta((weekday - first.isoweekday()) % 7 + 7 * (week - 1))
        return day if day.month == month else day - datetime.timedelta(7)

    def transitions(self, year):
        if year not in self.cache:
            result = []
            for (spec, time), before, after in zip(self.rules, (self.std, self.dst),
                                                   (self.dst, self.std)):
                days = (self.day(spec, year) - EPOCH).days
                result.append((days * 86400 + time - before[0], after))
            self.cache[year] = sorted(result)
        return self.cache[year]

    def after(self, t):
        """State at time t and the next change of it."""
        if not self.dst:
            return self.std, FOREVER, None
        year = (EPOCH + datetime.timedelta(seconds=t)).year
        events = [e for y in (year - 1, year, year + 1) for e in self.transitions(y)]
        state = None
        for when, new in events:
            if when > t:
                return state, when, new
            state = new


def day_specs(local):
    """Rule forms that select this day."""
    next_week = local + datetime.timedelta(7)
    weekday = local.isoweekday() % 7
    specs = [f"M{local.month}.{(local.day + 6) // 7}.{weekday}"] if local.day <= 28 else []
    if next_week.month != local.month:
        specs.append(f"M{local.month}.5.{weekday}")
    yday = datetime.datetime(2001, local.month, min(local.day, 28)).timetuple().tm_yday
    return specs + [f"J{yday + local.day - min(local.day, 28)}"]


def candidates(history, i, footer):
    state = history[i][1]
    yield Rule(footer)
    yield Rule("!" * state[1] + quote(state[2]) + hms(-state[0]))
    for k in (i + 1, i + 2):
        if k + 1 >= len(history):
            break
        one, two = history[k], history[k + 1]
        if one[1][1] == two[1][1]:
            continue
        if not one[1][1]:
            one, two = two, one
        dst, std = one[1], two[1]
        head = quote(std[2]) + hms(-std[0]) + quote(dst[2])
        if dst[0] != std[0] + 3600:
            head += hms(-dst[0])
        begin = EPOCH + datetime.timedelta(seconds=one[0] + std[0])
        end = EPOCH + datetime.timedelta(seconds=two[0] + dst[0])

        def forms(local):
            time = local.hour * 3600 + local.minute * 60 + local.second
            back = local - datetime.timedelta(1)
            for spec in day_specs(local):
                yield spec if time == 7200 else f"{spec}/{hms(time)}"
            if time == 0:
                for spec in day_specs(back):
                    yield f"{spec}/24"
        for a in forms(begin):
            for b in forms(end):
                yield Rule(f"{head},{a},{b}")


def agreement(rule, history, t):
    """How long the rule tells the truth from time t on."""
    i = max(k for k, (when, _) in enumerate(history) if when <= t)
    while True:
        state, when, new = rule.after(t)
        if state != history[i][1]:
            return t
        actual, actual_state = history[i + 1] if i + 1 < len(history) else (FOREVER, None)
        if (when, new) != (actual, actual_state):
            return min(when, actual)
        if when == FOREVER:
            return FOREVER
        t, i = when, i + 1


def make_eras(history, footer):
    if len(history) > 1 and "," in footer:      # the table stops before the rule starts to run
        rule, t = Rule(footer), history[-1][0]
        while t < 4e9:
            _, t, new = rule.after(t)
            history.append((t, new))
    eras, t = [], 0
    while t < FOREVER:
        i = max(k for k, (when, _) in enumerate(history) if when <= t)
        best = max(candidates(history, i, footer), key=lambda r: agreement(r, history, t))
        end = agreement(best, history, t)
        assert end > t
        if end > 4e9:
            end = FOREVER
        eras.append((t, best.text))
        t = end
    return eras


def main():
    base = Path(sys.argv[1] if len(sys.argv) > 1 else "/usr/share/zoneinfo")
    rules, eras, zones, known = {}, [], [], {}
    pool = 0
    for name in sorted(ZONES):
        history, footer = read_tzif(base / name)
        mine = tuple(make_eras(history, footer))
        for _, text in mine:
            if text not in rules:
                rules[text] = pool
                pool += len(text) + 1
        if mine not in known:
            known[mine] = len(eras)
            eras += [(t, rules[text]) for t, text in mine]
        zones.append((name, known[mine], len(mine)))
    version = "unknown"
    try:
        version = (base / "tzdata.zi").open().readline().split()[-1]
    except OSError:
        pass
    out = [f"/* Generated by mkzones.py from tz database {version} (public domain). */",
           "static const char zone_rules[] =",
           *(f'    "{text}\\0"' for text in rules), "    ;",
           "static const struct __attribute__((__packed__)) { uint32_t start; uint16_t rule; } zone_eras[] = {"]
    line = "   "
    for t, rule in eras:
        item = f" {{{t}u,{rule}}},"
        if len(line) + len(item) > 96:
            out.append(line)
            line = "   "
        line += item
    out += [line, "};",
            "static const struct { const char *name; uint16_t first, count; } zone_table[] = {",
            *(f'    {{ "{name}", {first}, {count} }},' for name, first, count in zones), "};",
            "static const char *const zone_aliases[][2] = {",
            *('    {{ "{}", "{}" }},'.format(*a.split("=")) for a in sorted(ALIASES)), "};"]
    sys.stdout.reconfigure(newline="\n")
    print("\n".join(out))


if __name__ == "__main__":
    main()
