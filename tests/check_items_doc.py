"""設定項目の定義（f2d_items_check --dump）と docs/02_設定項目.md の表を照らし合わせる。

使い方：python3 check_items_doc.py f2d_items_check docs/02_設定項目.md
"""
import re
import subprocess
import sys

TYPES = {"トラック": "track2", "選択": "select", "チェック": "check", "色": "color2", "色リスト": "colorlist", "ファイル": "file", "ボタン": "button"}
SHARED = ["動き", "乱流", "力の場", "障害物", "画面の端", "品質"]  # 流体化でも同じ項目
RESET = "初期値に戻す"
COUNTED = re.compile(r"^(.+?)1〜(\d)$")
HEX = re.compile(r"[0-9a-f]{6}")


def number(text):
    return float(text.replace("−", "-"))


def read_doc(path):
    """(効果, グループ, 区切りの番号か None, 見出しの条件, 行) を順に返す。"""
    effect = title = heading_condition = None
    count = 0
    rows = []
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n")
        if line.startswith("# "):
            effect = line[2:] if line[2:] in ("流体", "流体化") else None
        elif line.startswith("##"):
            title = line.lstrip("# ")
            condition = re.search(r"（種類＝(.+?)）", title)
            heading_condition = condition.group(1) if condition else ""
            title = re.sub(r"（.*?）", "", title).replace("流体化の基本", "基本")
            m = COUNTED.match(title)
            count = int(m.group(2)) if m else 0
            title = m.group(1) if m else title
        elif effect and title and (m := re.match(r"最初に「(.+?)」（選択、0〜4、初期値0、計算", line)):
            rows.append((effect, title, 0, "", [m.group(1), "選択", "0〜4", "0", "", "計算", ""]))
        elif effect and title and line.startswith("| ") and not line.startswith("| 名前"):
            cells = [c.strip() for c in line.strip("|").split("|")]
            rows.append((effect, title, count, heading_condition, cells))
    return rows


def full_name(title, k, name):
    if title == "基本" or (title == "プリセット"):
        return name if title == "基本" else f"{title}::{name}"
    return f"{title}{k if k else ''}::{name}"


def default_for(text, k):
    """「0（2〜4は−300・300・0）」のように書いた、k 番目の初期値。"""
    m = re.match(r"^(.*?)（(\d)(?:〜(\d))?は(.+)）$", text)
    if not m:
        return re.sub(r"（.*?）$", "", text) if not HEX.search(text) else text
    first, last = int(m.group(2)), int(m.group(3) or m.group(2))
    if k and first <= k <= last:
        return m.group(4).split("・")[k - first]
    return m.group(1)


def expected(row, k, previous):
    effect, title, _, heading_condition, (name, kind, choices, default, condition, use, _) = row
    e = {"effect": effect, "name": full_name(title, k, name), "type": TYPES[kind], "condition": condition or heading_condition}
    if use:
        e["use"] = "計算" if use.endswith("計算") else use
    value = default_for(default, k)
    if kind == "トラック":
        low, high = re.match(r"^([−\d.]+)〜([−\d.]+)", choices).groups()
        zero = re.search(r"0は「(.+?)」", choices)
        e.update(min=number(low), max=number(high), zero=zero.group(1) if zero else "", default=number(value))
        seconds = re.search(r"\d 秒", choices) is not None
        whole = name in ("レイヤー", "目標のレイヤー", "シード", "細かさ", "控えの間隔")
        e["step"] = 0.01 if seconds or name == "露出" else 1 if whole else 0.1
    elif kind == "選択":
        if choices == "同じ":
            options = previous["options"]
        elif m := re.match(r"^(\d)〜(\d)$", choices):
            options = [str(i) for i in range(int(m.group(1)), int(m.group(2)) + 1)]
        else:
            options = choices.split("／")
        e.update(options=options, default=value)
    elif kind == "チェック":
        e["default"] = value
    elif kind in ("色", "色リスト"):
        e["default"] = "|".join(HEX.findall(value))
    return e


def read_dump(program):
    text = subprocess.run([program, "--dump"], check=True, capture_output=True).stdout.decode("utf-8")
    items = []
    for line in text.replace("\r", "").splitlines():
        cells = line.split("\t")
        if len(cells) != 11:
            continue
        effect, kind, name, use, value, low, high, step, zero, options, conditions = cells
        items.append({"effect": effect, "type": kind, "name": name, "use": use, "default": value, "min": low, "max": high, "step": step, "zero": zero,
                      "options": options.split("|"), "conditions": dict(c.split(":", 1) if "::" not in c else c.rsplit(":", 1) for c in conditions.split(";") if c)})
    return items


def check_condition(e, item, items, k, errors):
    where = f'{e["effect"]}「{e["name"]}」'
    conditions = dict(item["conditions"])
    # 数で増える物は、数が足りないと隠れる
    counters = [c for c in conditions if c == "発生源の数" or c.endswith("::数")]
    if bool(k) != bool(counters):
        errors.append(f"{where}：数で出し入れする条件がない、または余分")
    for c in counters:
        shown = conditions.pop(c).split("|")
        if min(int(s) for s in shown) != max(k, min(int(o) for o in items[e["effect"], c]["options"])):
            errors.append(f"{where}：出る数が違う（{shown}）")
    if not e["condition"]:
        if conditions:
            errors.append(f"{where}：表にない条件がある（{conditions}）")
        return
    if len(conditions) != 1:
        errors.append(f'{where}：条件「{e["condition"]}」が1つに決まらない（{conditions}）')
        return
    (target, shown), = conditions.items()
    shown = shown.split("|")
    text = e["condition"]
    if text.startswith("基本の種類＝"):
        if target != "種類":
            errors.append(f"{where}：条件の項目が違う（{target}）")
        text = text[len("基本の種類＝"):]
    options = items[e["effect"], target]["options"]
    if items[e["effect"], target]["type"] == "check":
        want = ["オン"] if target.endswith(text) else None
    elif text.endswith("以外"):
        want = [o for o in options if o != text[:-2]]
    else:
        want = text.split("・")
    if shown != want:
        errors.append(f"{where}：出る条件が違う。表 {want}、定義 {shown}")


def main():
    program, doc = sys.argv[1:3]
    rows = read_doc(doc)
    # 流体化で使う共通のグループは、流体の表と照らし合わせる
    rows += [("流体化", *r[1:]) for r in rows if r[0] == "流体" and r[1] in SHARED]
    dump = [d for d in read_dump(program) if not d["name"].startswith("診断")]
    items = {(d["effect"], d["name"]): d for d in dump}
    errors, seen = [], set()
    groups = {}
    previous = None
    for row in rows:
        groups.setdefault((row[0], row[1]), []).append(row)
        for k in range(1, row[2] + 1) if row[2] else [0]:
            e = expected(row, k, previous)
            key = e["effect"], e["name"]
            seen.add(key)
            item = items.get(key)
            if not item:
                errors.append(f"{key[0]}「{key[1]}」が定義にない")
                continue
            for field, want in e.items():
                if field in ("effect", "name", "condition"):
                    continue
                got = float(item[field]) if isinstance(want, (int, float)) else item[field]
                if got != want:
                    errors.append(f"{key[0]}「{key[1]}」の {field} が違う。表 {want}、定義 {got}")
            if e["type"] != "button":
                check_condition(e, item, items, k, errors)
        previous = e
    for effect, title in groups:
        if title == "プリセット":
            continue
        key = effect, f"{title}::{RESET}"
        seen.add(key)
        if key not in items:
            errors.append(f"{effect}「{key[1]}」のボタンがない")
    for key, d in items.items():
        if d["type"] not in ("group", "separator") and key not in seen:
            errors.append(f"{key[0]}「{key[1]}」が表にない")
    for e in errors:
        print("NG:", e)
    print(f"表の行 {len(rows)}、照らし合わせた項目 {len(seen)}、問題 {len(errors)} 件")
    return 1 if errors or len(seen) < 100 else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
