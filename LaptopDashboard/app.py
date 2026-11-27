# -----------------------------------------------------------------------------
# LAPTOP DASHBOARD APP
#
# WHAT: Runs on a laptop (or any machine) on the same WiFi network as the
#       Giga. giga_client.py's background thread polls the Giga's own
#       small JSON API (WebApi.cpp on the board) once a second; this
#       Flask app just serves a fuller website built from that data --
#       live auto-updating values, real trend charts (Chart.js),
#       unbounded history -- none of which the Giga itself has the
#       RAM/CPU to do well.
#
# HOW:  All the actual Giga communication (polling, command forwarding)
#       lives in giga_client.py -- see that file to change the Giga's
#       IP/credentials. This file is only Flask routes: each one either
#       reads giga_client's cached state or forwards a command through it.
#       The browser never talks to the Giga directly.
# -----------------------------------------------------------------------------

from flask import Flask, jsonify, render_template, request

import giga_client
import supabase_push

app = Flask(__name__)


@app.route("/")
def index():
    return render_template("dashboard.html")


@app.route("/api/status")
def api_status():
    return jsonify(giga_client.get_latest_status())


@app.route("/api/history")
def api_history():
    return jsonify(giga_client.get_history())


@app.route("/api/config", methods=["GET"])
def api_config_get():
    return jsonify({"gigaHost": giga_client.get_giga_host()})


@app.route("/api/config", methods=["POST"])
def api_config_set():
    try:
        giga_client.set_giga_host(request.args.get("host", ""))
        return jsonify({"ok": True, "gigaHost": giga_client.get_giga_host()})
    except ValueError as exc:
        return jsonify({"error": str(exc)}), 400


@app.route("/api/relay", methods=["POST"])
def api_relay():
    body, status = giga_client.forward_command("/api/relay", {
        "name": request.args.get("name", ""),
        "state": request.args.get("state", "0"),
    })
    return jsonify(body), status


@app.route("/api/relay/all", methods=["POST"])
def api_relay_all():
    body, status = giga_client.forward_command("/api/relay/all", {
        "state": request.args.get("state", "0"),
    })
    return jsonify(body), status


@app.route("/api/charge", methods=["POST"])
def api_charge():
    body, status = giga_client.forward_command("/api/charge", {
        "action": request.args.get("action", ""),
    })
    return jsonify(body), status


@app.route("/api/reset", methods=["POST"])
def api_reset():
    # The actual "has this been physically checked?" confirmation lives in
    # the browser (dashboard.html's confirm() dialog, before this request
    # is ever sent) -- this route just forwards the already-confirmed
    # command through to the Giga's own /api/reset (WebApi.cpp), which
    # clears both controllers' faults but deliberately does NOT resume
    # charging on its own.
    body, status = giga_client.forward_command("/api/reset", {})
    return jsonify(body), status


@app.route("/api/supabase/status", methods=["GET"])
def api_supabase_status():
    return jsonify(supabase_push.status())


@app.route("/api/supabase/key", methods=["POST"])
def api_supabase_set_key():
    # Read from the JSON body, not a query param like this file's other
    # routes -- a secret key ending up in a URL (and therefore in access
    # logs, browser history, etc.) is exactly what this whole "memory
    # only, never on disk" design is trying to avoid.
    body = request.get_json(silent=True) or {}
    supabase_push.set_secret_key(body.get("key", ""))
    return jsonify(supabase_push.status())


@app.route("/api/supabase/key", methods=["DELETE"])
def api_supabase_clear_key():
    supabase_push.clear_secret_key()
    return jsonify(supabase_push.status())


@app.route("/api/supabase/toggle", methods=["POST"])
def api_supabase_toggle():
    supabase_push.set_enabled(request.args.get("enabled", "0") == "1")
    return jsonify(supabase_push.status())


if __name__ == "__main__":
    giga_client.start_polling()
    # WHY 5050, NOT FLASK'S USUAL 5000 (OR 8000): macOS's AirPlay Receiver
    # grabs 5000 by default, and 8000 is a common dev-server default too --
    # both of those were already taken on the machine this was built on.
    # 5050 avoids both known collisions.
    app.run(host="0.0.0.0", port=5050, debug=False)
