# -----------------------------------------------------------------------------
# SUPABASE PUSH MODULE
#
# WHAT: Pushes the latest Giga status snapshot to a Supabase project every
#       PUSH_INTERVAL_S, so a publicly-reachable page (outside this laptop's
#       own local network) can show live telemetry -- read there via
#       Supabase's public "publishable" key, written here via the separate
#       "secret" key, which is never shown in that public page and bypasses
#       Row Level Security entirely (so a stranger holding the publishable
#       key can SELECT but can never INSERT/UPDATE/DELETE).
#
# HOW: Uses the official `supabase-py` client (Supabase's own recommended
#       approach, not hand-rolled REST calls).
#
# WHY THE SECRET KEY LIVES IN MEMORY ONLY, NEVER ON DISK -- per the user's
#       explicit request: this key bypasses every Row Level Security policy
#       on the project, so it's held only as a plain Python variable in
#       this running process. set_secret_key() is called from a route the
#       local dashboard's own UI posts to (app.py); nothing ever writes it
#       to a file. Restarting app.py forgets it completely -- the operator
#       re-enters it each session, by design, not as a missing feature.
#
# WHY A SEPARATE "enabled" FLAG, INDEPENDENT OF "key known": the operator
#       asked for these as two different actions -- pausing public pushing
#       for a while (e.g. during private bench testing) shouldn't require
#       forgetting and re-typing the key, and simply knowing the key
#       shouldn't silently start broadcasting either. Both default to
#       "off"/"not known" on every process start -- nothing pushes until
#       the operator explicitly does both, each session.
#
# WHY A SEPARATE MODULE FROM giga_client.py: same reasoning giga_client.py's
#       own module comment gives for being separate from app.py -- "talk to
#       the Giga" and "talk to Supabase" are independent concerns.
#       giga_client.py's poll loop just calls maybe_push() with whatever it
#       already fetched; this module doesn't know anything about the Giga.
# -----------------------------------------------------------------------------

import time

from supabase import create_client

# Not sensitive -- this exact URL is already embedded in PublicDashboard's
# own page source, which anyone can view. Only the secret key below is
# treated as a secret.
PROJECT_URL = "https://rcpzmbtscqvrbcxpjhqh.supabase.co"

PUSH_INTERVAL_S = 5.0   # Matches the "refresh every 5s" the public page targets
# How long a telemetry_history row is kept before this module deletes it on
# a later push -- bounds the free-tier table's growth. At one row/5s, 72
# hours is ~51,840 rows -- comfortably small for a jsonb-per-row table, but
# tune this down if Supabase's dashboard shows the table approaching the
# project's storage quota.
HISTORY_RETENTION_HOURS = 72

_last_push_time = 0.0
_secret_key = None    # In-memory only -- see the module comment above
_push_enabled = False # In-memory only, independent of _secret_key -- see above
_client = None        # Rebuilt whenever the key changes -- see _get_client()


def set_secret_key(key):
    """Called from app.py's /api/supabase/key route, with whatever the
    operator just typed into the local dashboard's own page this session.
    A blank/whitespace-only value is treated the same as "no key" (see
    has_key()), not stored as a literal empty string key."""
    global _secret_key, _client
    key = (key or "").strip()
    _secret_key = key if key else None
    _client = None   # Force _get_client() to rebuild against the new key


def clear_secret_key():
    """Forgets the key immediately, without waiting for a process restart --
    also turns off pushing, since there's no key left to push with."""
    global _secret_key, _client, _push_enabled
    _secret_key = None
    _client = None
    _push_enabled = False


def has_key():
    return _secret_key is not None


def set_enabled(enabled):
    """Independent of has_key() -- see the module comment on why these are
    two separate actions. Turning this on with no key set yet is harmless:
    maybe_push() still no-ops until has_key() is also true."""
    global _push_enabled
    _push_enabled = bool(enabled)


def is_enabled():
    return _push_enabled


def status():
    """One call for app.py's /api/supabase/status route -- never includes
    the key itself, only whether one is currently known."""
    return {"hasKey": has_key(), "enabled": is_enabled()}


def _get_client():
    global _client
    if _client is None:
        _client = create_client(PROJECT_URL, _secret_key)
    return _client


def maybe_push(status_data):
    """Called from giga_client.py's poll loop with every fresh status dict
    (never with an error marker -- see the call site). No-ops unless BOTH
    has_key() and is_enabled() are true. Gates its own PUSH_INTERVAL_S
    pacing internally so the 1s Giga-poll loop can call this every time
    without flooding Supabase. Never raises -- a Supabase outage (or
    pushing just not turned on) must not break local Giga polling, which
    has nothing to do with this."""
    global _last_push_time
    if not (has_key() and is_enabled()):
        return
    now = time.time()
    if now - _last_push_time < PUSH_INTERVAL_S:
        return
    _last_push_time = now
    try:
        client = _get_client()
        # upsert() on the primary key (id=1) -- always one row, the latest snapshot.
        client.table("telemetry_latest").upsert({"id": 1, "data": status_data}).execute()
        # Plain insert -- append-only history for the public page's trend charts.
        client.table("telemetry_history").insert({"data": status_data}).execute()
        cutoff = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() - HISTORY_RETENTION_HOURS * 3600))
        client.table("telemetry_history").delete().lt("created_at", cutoff).execute()
    except Exception as exc:
        print(f"[supabase_push] push failed (will retry next interval): {exc}")
