#!/usr/bin/env python3
"""Life-event logger for the AG3D owner.

Usage:
  python life_log.py add "<raw text>"           # parse a free-form status message
  python life_log.py return "<raw text>"        # paired return event -> closes open event
  python life_log.py stats                      # recompute LIFE_STATS.md

Events land in F:\AG3D\life_log.json; the human-readable summary is
F:\AG3D\LIFE_STATS.md. Deterministic, no network.
"""
import json, os, re, sys, datetime

ROOT = r"F:\AG3D"
LOG = os.path.join(ROOT, "life_log.json")
STATS = os.path.join(ROOT, "LIFE_STATS.md")

TYPES = {
    "sleep": ["спать", "сплю", "пойду спать", "на сон", "ночь"],
    "break": ["срать", "отош", "отход", "треш", "туалет", "перерыв"],
    "class": ["заняти", "учеб", "универ", "пара"],
    "training": ["тренировк", "тренаж", "спортзал", "тренинг"],
    "errand": ["по делам", "ушел", "ушла", "дела"],
    "away": [],
    "return": ["вернулся", "вернулась", "я тут", "проснулся", "снова тут", "я дома"],
}

def now():
    return datetime.datetime.now().strftime("%Y-%m-%d %H:%:%M:%S")

def parse_duration_min(text):
    m = re.search(r"(\d+(?:[.,]\d+)?)\s*(ч|час|часа|часов|h|мин|минут|m)", text, re.I)
    if not m:
        return None
    val = float(m.group(1).replace(",", "."))
    unit = m.group(2).lower()
    return val * 60.0 if unit in ("ч", "час", "часа", "часов", "h") else val

def classify(text):
    t = text.lower()
    for etype, keys in TYPES.items():
        if etype == "return":
            continue
        if any(k in t for k in keys):
            return etype
    if any(k in t for k in TYPES["return"]):
        return "return"
    return "away"

def load():
    with open(LOG, encoding="utf-8") as f:
        return json.load(f)

def save(data):
    with open(LOG, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=2)

def add(raw):
    data = load()
    etype = classify(raw)
    ev = {
        "timestamp": now(),
        "event_type": etype,
        "raw_text": raw,
        "expected_duration_min": parse_duration_min(raw) if etype != "return" else None,
        "actual_duration_min": None,
    }
    data["events"].append(ev)
    save(data)
    recompute_stats(data)
    print(f"logged: {ev['timestamp']} type={etype} expected={ev['expected_duration_min']}")
    return ev

def ret(raw):
    data = load()
    # close the most recent open event (actual_duration_min is None)
    open_ev = None
    for ev in reversed(data["events"]):
        if ev["event_type"] != "return" and ev["actual_duration_min"] is None:
            open_ev = ev
            break
    t = now()
    ev = {"timestamp": t, "event_type": "return", "raw_text": raw,
          "expected_duration_min": None, "actual_duration_min": None}
    if open_ev:
        t0 = datetime.datetime.strptime(open_ev["timestamp"], "%Y-%m-%d %H:%M:%S")
        t1 = datetime.datetime.strptime(t, "%Y-%m-%d %H:%M:%S")
        mins = (t1 - t0).total_seconds() / 60.0
        open_ev["actual_duration_min"] = round(mins, 1)
        ev["actual_duration_min"] = round(mins, 1)
    data["events"].append(ev)
    save(data)
    recompute_stats(data)
    if open_ev:
        print(f"closed: {open_ev['event_type']} from {open_ev['timestamp']} -> {mins:.1f} min")
    else:
        print(f"return logged at {t} (no open event)")
    return ev

def recompute_stats(data):
    evs = data["events"]
    today = datetime.date.today()
    week = today - datetime.timedelta(days=6)
    def dur(ev):
        return ev.get("actual_duration_min") or 0.0
    def day_of(ev):
        try:
            return datetime.datetime.strptime(ev["timestamp"], "%Y-%m-%d %H:%M:%S").date()
        except Exception:
            return None
    def agg(sel):
        n = 0; mins = 0.0
        for ev in evs:
            if sel(ev):
                n += 1; mins += dur(ev)
        return n, round(mins, 1)
    t_sleep = agg(lambda e: e["event_type"] == "sleep" and day_of(e) == today)
    t_break = agg(lambda e: e["event_type"] == "break" and day_of(e) == today)
    t_class = agg(lambda e: e["event_type"] == "class" and day_of(e) == today)
    t_train = agg(lambda e: e["event_type"] == "training" and day_of(e) == today)
    t_other = agg(lambda e: e["event_type"] in ("away", "errand") and day_of(e) == today)
    w_sleep_events = [e for e in evs if e["event_type"] == "sleep" and day_of(e) and week <= day_of(e) <= today and dur(e) > 0]
    w_sleep_min = sum(dur(e) for e in w_sleep_events)
    w_sleep = (len(w_sleep_events), round(w_sleep_min / max(1, len(w_sleep_events)), 1), round(w_sleep_min, 1))
    w_break = agg(lambda e: e["event_type"] == "break" and day_of(e) and week <= day_of(e) <= today)
    w_train = agg(lambda e: e["event_type"] == "training" and day_of(e) and week <= day_of(e) <= today)
    w_class = agg(lambda e: e["event_type"] == "class" and day_of(e) and week <= day_of(e) <= today)
    rows = []
    for ev in evs[-12:][::-1]:
        rows.append("| {timestamp} | {event_type} | {raw_text} | {exp} | {act} |".format(
            timestamp=ev["timestamp"], event_type=ev["event_type"], raw_text=ev["raw_text"].replace("|", "/"),
            exp="" if ev.get("expected_duration_min") is None else ev["expected_duration_min"],
            act="" if ev.get("actual_duration_min") is None else ev["actual_duration_min"]))
    if not rows:
        rows = ["| — | — | — | — | — |"]
    content = f"""# LIFE_STATS — статистика режима владельца

Обновляется автоматически при каждом событии из `life_log.json` (скрипт `AG3dC++\\tools\\life_log.py`).

## Сегодня ({today})

| Метрика | Значение |
|---|---|
| Сон, мин | {t_sleep[1]} ({t_sleep[0]} раз) |
| Перерывы/отходы (в т.ч. туалет), шт / мин | {t_break[0]} / {t_break[1]} |
| Тренировки, шт / мин | {t_train[0]} / {t_train[1]} |
| Занятия/учёба, шт / мин | {t_class[0]} / {t_class[1]} |
| Прочие дела/уходы, шт / мин | {t_other[0]} / {t_other[1]} |

## За 7 дней ({week} … {today})

| Метрика | Значение |
|---|---|
| Ночей со сном | {w_sleep[0]} |
| Сон всего, мин | {w_sleep[2]} |
| Сон в среднем за ночь, мин | {w_sleep[1]} |
| Перерывы/отходы, шт / мин | {w_break[0]} / {w_break[1]} |
| Тренировки, шт / мин | {w_train[0]} / {w_train[1]} |
| Занятия, шт / мин | {w_class[0]} / {w_class[1]} |

## Последние события

| Время | Тип | Исходный текст | Ожидалось, мин | Фактически, мин |
|---|---|---|---|---|
{chr(10).join(rows)}
"""
    with open(STATS, "w", encoding="utf-8") as f:
        f.write(content)
    print("stats recomputed ->", STATS)

def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    cmd = sys.argv[1]
    raw = sys.argv[2] if len(sys.argv) > 2 else ""
    if cmd == "add":
        add(raw)
    elif cmd == "return":
        ret(raw)
    elif cmd == "stats":
        recompute_stats(load())
    return 0

if __name__ == "__main__":
    sys.exit(main())
