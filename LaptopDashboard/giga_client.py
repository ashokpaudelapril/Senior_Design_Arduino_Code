# -----------------------------------------------------------------------------
# GIGA CLIENT MODULE
#
# WHAT: Owns all communication with the Giga's own JSON API (WebApi.cpp on
#       the board, served alongside its own built-in page by
#       WebDashboard.cpp) -- the background polling thread, the in-memory
#       latest-status/history cache, and the one helper (forward_command)
#       used to relay a relay/charge command to the board.
#
# WHY A SEPARATE MODULE FROM app.py: keeps "talk to the Giga" and "serve a
#       website" as two independent concerns, mirroring the same split the
#       firmware itself makes between WebApi.cpp (the data/commands) and
#       WebPage.cpp (the page) -- app.py's Flask routes are thin wrappers
#       around what's in here and don't need to know how the data was
#       actually fetched, and this module doesn't need to know anything
#       about Flask.
#
# WHY THE GIGA'S HOST IS RUNTIME STATE, NOT JUST A CONSTANT HERE: the
#       Giga's IP can change (different network, a router/hotspot handing
#       out a new DHCP lease, switching between the two candidate
#       networks in Config.h). Editing this file every time was exactly
#       the friction this was built to remove -- GIGA_HOST_DEFAULT below
#       is only the fallback for a completely fresh install; the real
#       current value lives in _giga_host (settable from the dashboard's
#       own "Giga IP" field -- see set_giga_host() and app.py's
#       /api/config route) and is persisted to giga_config.json so it
#       survives restarting this app.
# -----------------------------------------------------------------------------

import json
import os
import threading
import time

import requests

import supabase_push

# --- Config: edit these to match your setup -----------------------------
GIGA_HOST_DEFAULT = "192.168.1.100"   # fallback ONLY until something is saved via the dashboard's "Giga IP" field
GIGA_PORT = 80
GIGA_AUTH = ("admin", "uwbg2026")   # must match Config.h's DASHBOARD_USERNAME/PASSWORD
POLL_INTERVAL_S = 1.0
POLL_TIMEOUT_S = 5   # per-request timeout -- see _poll_loop()'s comment on why this isn't tighter
HISTORY_MAX_SAMPLES = 7200   # ~2 hours at one sample/second -- far beyond the Giga's own old 1-hour RAM buffer
# How many CONSECUTIVE failed polls in a row before the dashboard is told
# the Giga is actually unreachable -- see _poll_loop()'s comment.
CONSECUTIVE_FAILURES_BEFORE_ERROR = 3
# --------------------------------------------------------------------------

CONFIG_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "giga_config.json")

# One lock guards _giga_host, _latest_status, and _history -- the poll
# thread writes, Flask's request-handling threads read, and plain Python
# variables/dicts/lists aren't safe to read mid-write from another thread
# without one.
_state_lock = threading.Lock()
_giga_host = GIGA_HOST_DEFAULT
_latest_status = {"error": "not polled yet"}
_history = []   # list of samples -- see _sample_from_status() for the shape


def _load_saved_host():
    """Runs once at import time. If a Giga IP was saved on a previous run
    (via set_giga_host()), use that instead of GIGA_HOST_DEFAULT -- a
    missing or corrupt file just means "nothing saved yet", not an
    error."""
    global _giga_host
    try:
        with open(CONFIG_PATH) as f:
            saved = json.load(f).get("giga_host")
        if saved:
            _giga_host = saved
    except (FileNotFoundError, json.JSONDecodeError, OSError):
        pass


_load_saved_host()


def get_giga_host():
    with _state_lock:
        return _giga_host


def set_giga_host(host):
    """Called from app.py's POST /api/config -- the dashboard's own "Giga
    IP" field. Takes effect immediately (the poll loop re-reads
    _giga_host every cycle via _giga_url()) and is written to
    giga_config.json so it's still remembered the next time this app is
    started, with no code edit required."""
    global _giga_host, _latest_status
    host = host.strip()
    if not host:
        raise ValueError("Giga IP/host cannot be empty")

    with _state_lock:
        _giga_host = host
        # The old history/status were readings from whatever device was
        # at the PREVIOUS address -- keeping them would plot two
        # different devices' data as one continuous line.
        _history.clear()
        _latest_status = {"error": "not polled yet"}

    try:
        with open(CONFIG_PATH, "w") as f:
            json.dump({"giga_host": host}, f)
    except OSError:
        pass   # couldn't persist (e.g. read-only filesystem) -- not fatal, just won't survive a restart


def _giga_url(path):
    return f"http://{get_giga_host()}:{GIGA_PORT}{path}"


def _sample_from_status(data):
    """Pulls one flat history sample out of a full /api/status snapshot --
    every power branch, both duty cycles, efficiency, and both GaN
    temperatures (None if the probes weren't ready yet), so the
    dashboard's charts can plot any of them without re-fetching anything."""
    power = data.get("power", {})
    temps = data.get("temps", {})

    def point(key):
        p = power.get(key, {})
        return {"v": p.get("v", 0.0), "i": p.get("i", 0.0), "w": p.get("w", 0.0)}

    return {
        "t": time.time(),
        "solar": point("solar"),
        "wind": point("wind"),
        "extBattery": point("extBattery"),
        "battery": point("battery"),
        "load": point("load"),
        "load1": point("load1"),
        "load2": point("load2"),
        "load3": point("load3"),
        "load4": point("load4"),
        "dutyPercent": data.get("dutyPercent", 0.0),
        "buckDutyPercent": data.get("buckDutyPercent", 0.0),
        "efficiencyPercent": data.get("efficiencyPercent", 0.0),
        "boostTempC": temps.get("boostC") if temps.get("valid") else None,
        "buckTempC": temps.get("buckC") if temps.get("valid") else None,
    }


def _poll_loop():
    """Runs forever in a background thread (see start_polling()). Every
    POLL_INTERVAL_S, fetches the Giga's full status snapshot and appends
    one history sample -- the same pattern the board's own (now removed)
    HistoryLog.cpp used, just with a far larger window since this isn't
    RAM-constrained.

    WHY A FAILURE DEBOUNCE, NOT "ONE TIMEOUT = UNREACHABLE": the Giga's
    WiFi link has observed jitter (ping times ranging ~4-56ms on the
    local network, and the board occasionally taking a few seconds under
    load) -- a single slow response used to immediately flip
    _latest_status to an error, which the dashboard's own JS treats as
    "don't trust this snapshot" and skips re-rendering power/relay data
    entirely (see dashboard.html's refreshStatus()). The visible result
    was the whole page looking "stuck," frozen on whatever it last
    rendered, even seconds after the Giga had already recovered. Now a
    transient blip is logged and ignored -- the dashboard keeps showing
    the last known-good snapshot -- and only CONSECUTIVE_FAILURES_
    BEFORE_ERROR in a row (a real, sustained outage) actually reports
    "unreachable"."""
    global _latest_status
    consecutive_failures = 0
    while True:
        try:
            resp = requests.get(_giga_url("/api/status"), auth=GIGA_AUTH, timeout=POLL_TIMEOUT_S)
            resp.raise_for_status()
            data = resp.json()
            consecutive_failures = 0
            with _state_lock:
                _latest_status = data
                _history.append(_sample_from_status(data))
                if len(_history) > HISTORY_MAX_SAMPLES:
                    del _history[0]
            # Outside the lock -- this does network I/O (a Supabase round
            # trip), which shouldn't hold up Flask request handlers that
            # also want _state_lock. Gates its own 5s pacing internally and
            # never raises, so a Supabase hiccup can't affect local polling.
            supabase_push.maybe_push(data)
        except Exception as exc:
            consecutive_failures += 1
            if consecutive_failures >= CONSECUTIVE_FAILURES_BEFORE_ERROR:
                # A real, sustained outage -- replace the latest status
                # with an error marker instead of leaving stale data
                # looking current; the page's own polling will show
                # "unreachable".
                with _state_lock:
                    _latest_status = {"error": str(exc)}
            # else: just a blip -- keep serving the last good snapshot,
            # try again next tick.
        time.sleep(POLL_INTERVAL_S)


def start_polling():
    threading.Thread(target=_poll_loop, daemon=True).start()


def get_latest_status():
    with _state_lock:
        return _latest_status


def get_history():
    with _state_lock:
        return list(_history)


def forward_command(path, params):
    """Every command route in app.py does the same thing: GET the Giga's
    matching /api/... route (it only ever speaks GET, regardless of what
    method the browser used to reach Flask) and hand back the JSON body
    and status code to relay onward."""
    try:
        resp = requests.get(_giga_url(path), params=params, auth=GIGA_AUTH, timeout=3)
        return resp.json(), resp.status_code
    except Exception as exc:
        return {"error": str(exc)}, 502
