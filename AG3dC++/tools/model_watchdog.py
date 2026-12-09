#!/usr/bin/env python3
"""AG3D model watchdog.

Scans the local assistant session logs for recent rate-limit / quota / auth /
context-limit errors. When one is found, rotates the default `model` in
F:\AG3D\opencode.jsonc to the next entry of the fallback chain
(.opencode/FALLBACK_CHAIN.md), so the main session and every newly spawned
worker automatically move to a working model.

Run periodically (scheduled task: every 15 min). Safe to run repeatedly.
"""
import json, os, re, sys, time, glob

ROOT = r"F:\AG3D"
CONFIG = os.path.join(ROOT, "opencode.jsonc")
LOG = r"F:\WinTemp\model_watchdog.log"
CHAIN_FILE = os.path.join(ROOT, ".opencode", "FALLBACK_CHAIN.md")
OPENCODE_STORE = os.path.expanduser(r"~\.local\share\opencode")

CHAIN = [
    "nvidia/mistralai/mistral-large-4-1t-a52b#high",
    "nvidia/nvidia/nemotron-3-ultra-550b-a55b#high",
    "nvidia/stepfun-ai/step-5-preview#max",
    "nvidia/minimaxai/minimax-m3.1-flash#thinking",
    "nvidia/nvidia/nemotron-3.5-super-vl-120b-a12b#thinking",
    "nvidia/z-ai/glm-5.3-flash#thinking",
    "nvidia/nvidia/nemotron-3.5-bolt-e4b#thinking",
    "nvidia/nvidia/nemotron-3.5-lightning-30b-a3b#thinking",
    "nvidia/nvidia/nemotron-3-nano-omni-30b-a3b-reasoning#max",
    "opencode/hy4-flash-free#high",
    "opencode/tidepool-alpha-free#max",
    "opencode/seaglass-alpha-free#max",
    "opencode/nemotron-3.5-super-vl-free#xhigh",
    "opencode/nemotron-3.5-lightning-free",
    "opencode/deepseek-v4.1-flash-free#max",
    "opencode/flint-40b-free#max",
]

ERROR_PATTERNS = [
    r"Free usage limit reached",
    r"rate.?limit", r"\b429\b", r"\b401\b", r"\b403\b",
    r"insufficient_quota", r"quota", r"api.?key.{0,30}(invalid|blocked|revoked)",
    r"Requested token count exceeds", r"context length",
    r"stream ended without finish_reason", r"upstream request failed",
]

def log(msg):
    line = time.strftime("%Y-%m-%d %H:%M:%S") + " " + msg
    print(line)
    try:
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(line + "\n")
    except OSError:
        pass

def find_recent_errors(minutes=20):
    cutoff = time.time() - minutes * 60
    hits = []
    if not os.path.isdir(OPENCODE_STORE):
        return hits
    for path in glob.glob(os.path.join(OPENCODE_STORE, "**", "*"), recursive=True):
        try:
            if not os.path.isfile(path) or os.path.getmtime(path) < cutoff:
                continue
            if os.path.getsize(path) > 8 * 1024 * 1024:
                continue
            with open(path, "r", encoding="utf-8", errors="ignore") as f:
                text = f.read()
        except OSError:
            continue
        for pat in ERROR_PATTERNS:
            if re.search(pat, text, re.I):
                hits.append((path, pat))
                break
    return hits

def load_config():
    with open(CONFIG, "r", encoding="utf-8") as f:
        raw = f.read()
    # strip full-line // comments for JSON parsing, keep original for rewrite
    stripped = "\n".join(re.sub(r"^(\s*)//.*", r"\1", ln) for ln in raw.splitlines())
    return raw, json.loads(stripped)

def save_config_model(raw, new_model):
    new_raw = re.sub(r'("model"\s*:\s*")[^"]*(")', lambda m: m.group(1) + new_model + m.group(2), raw, count=1)
    with open(CONFIG, "w", encoding="utf-8") as f:
        f.write(new_raw)

def find_recent_errors_for(model, minutes=20):
    """Only count error lines that mention the current default model, so
    subagent quota errors on other models never rotate the main model."""
    cutoff = time.time() - minutes * 60
    model_key = model.split("/")[-1].split("#")[0]
    hits = []
    if not os.path.isdir(OPENCODE_STORE):
        return hits
    for path in glob.glob(os.path.join(OPENCODE_STORE, "**", "*"), recursive=True):
        try:
            if not os.path.isfile(path) or os.path.getmtime(path) < cutoff:
                continue
            if os.path.getsize(path) > 8 * 1024 * 1024:
                continue
            with open(path, "r", encoding="utf-8", errors="ignore") as f:
                for ln in f:
                    if model_key in ln and any(re.search(p, ln, re.I) for p in ERROR_PATTERNS):
                        hits.append((path, ln.strip()[:80]))
                        break
        except OSError:
            continue
    return hits

def main():
    raw, cfg = load_config()
    current = cfg.get("model", CHAIN[0])
    hits = find_recent_errors_for(current)
    if not hits:
        log("watchdog: no recent errors for current model %s" % current)
        return 0
    try:
        idx = CHAIN.index(current)
    except ValueError:
        idx = 0
    nxt = CHAIN[min(idx + 1, len(CHAIN) - 1)]
    if nxt == current:
        log("watchdog: already at end of chain (%s); current-model errors: %d" % (current, len(hits)))
        return 0
    save_config_model(raw, nxt)
    log("watchdog: current model %s errored (%s) -> default => %s"
        % (current, hits[0][1], nxt))
    return 1

if __name__ == "__main__":
    sys.exit(main())
