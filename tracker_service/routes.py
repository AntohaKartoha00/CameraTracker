import time
from dataclasses import asdict

from flask import Flask, jsonify, request
from flask_cors import CORS

import esp32_client

from config import (
    START_PAN,
    START_TILT,
    SCAN_PAN_MIN,
    SCAN_PAN_MAX,
    TARGET_CLASSES,
    CAPTURE_INTERVAL,
    YOLO_MODEL,
    EMA_ALPHA,
    LERP,
    TELEGRAM_DETECTION_INTERVAL,
)

from state import state, state_lock
from tracker import ensure_tracker_thread
from esp32_client import (
    set_esp32_ip,
    read_esp32_angles,
    send_esp32_angles,
)
from telegram_bot import (
    send_telegram_test,
    send_tracking_started,
    send_scan_started,
    send_tracking_stopped,
    send_security_started,
    send_security_stopped,
    get_telegram_status,
)


app = Flask(__name__)
CORS(app)


# ============================================================
# BASIC ROUTES
# ============================================================

@app.route("/")
def index():
    return jsonify({
        "service": "ESP32 YOLO Tracker",
        "ok": True,
        "endpoints": [
            "/set-esp32",
            "/start",
            "/scan/start",
            "/scan/stop",
            "/set-target",
            "/stop",
            "/status",
            "/center",
            "/sync",
            "/telegram/test",
            "/security/start",
            "/security/stop",
            "/security/status",
            "/security/test-start",
        ],
    })


@app.route("/set-esp32")
def set_esp32():
    ip = request.args.get("ip", "").strip()

    if not ip:
        return jsonify({
            "ok": False,
            "message": "Missing ip parameter",
        }), 400

    set_esp32_ip(ip)

    return jsonify({
        "ok": True,
        "esp32_ip": esp32_client.ESP32_IP,
        "capture_url": esp32_client.ESP32_CAPTURE_URL,
        "move_url": esp32_client.ESP32_MOVE_URL,
        "servo_status_url": esp32_client.ESP32_SERVO_STATUS_URL,
        "message": "ESP32 IP updated",
    })


@app.route("/start")
def start_tracking():
    if not esp32_client.ESP32_IP:
        return jsonify({
            "ok": False,
            "tracking_enabled": False,
            "message": "ESP32 IP is not set. Open ESP32 web page and press Start Auto again.",
            "telegram": get_telegram_status(),
        }), 400

    angles = read_esp32_angles()

    with state_lock:
        if angles is not None:
            state.pan, state.tilt = angles

        state.tracking_enabled = True
        state.auto_scan_enabled = False

        state.security_enabled = False
        state.security_alert_active = False

        state.current_mode = "tracking"
        state.message = "Tracking started"
        state.last_error = ""

        state.smooth_error_x = 0.0
        state.smooth_error_y = 0.0

        state.telegram_start_sent = False
        state.telegram_scan_sent = False
        state.telegram_stop_sent = False

        state.telegram_last_detection_time = 0.0
        state.telegram_detection_photos_sent = 0
        state.telegram_last_detection_object = ""
        state.telegram_last_detection_confidence = 0.0
        state.telegram_target_visible = False
        state.telegram_target_lost_since = 0.0

        state.target_pan = state.pan
        state.target_tilt = state.tilt

        pan = state.pan
        tilt = state.tilt
        target_name = state.target_class_name

    ensure_tracker_thread()

    telegram_ok = send_tracking_started(
        target_name=target_name,
        esp32_ip=esp32_client.ESP32_IP,
        pan=pan,
        tilt=tilt,
    )

    with state_lock:
        state.telegram_start_sent = telegram_ok

        if telegram_ok:
            state.message = "Tracking started. Telegram message sent."
        else:
            state.message = "Tracking started. Telegram message failed."

    return jsonify({
        "ok": True,
        "tracking_enabled": True,
        "auto_scan_enabled": False,
        "security_enabled": False,
        "telegram_start_sent": telegram_ok,
        "telegram": get_telegram_status(),
        "message": "Tracking started",
        "pan": round(pan, 2),
        "tilt": round(tilt, 2),
        "target_name": target_name,
    })


@app.route("/set-target")
def set_target():
    try:
        class_id = int(request.args.get("class_id", "0"))

    except ValueError:
        return jsonify({
            "ok": False,
            "message": "Invalid class_id",
        }), 400

    target_name = TARGET_CLASSES.get(class_id, f"class_{class_id}")

    with state_lock:
        state.target_class_id = class_id
        state.target_class_name = target_name
        state.smooth_error_x = 0.0
        state.smooth_error_y = 0.0
        state.message = f"Target changed to {target_name}"

    return jsonify({
        "ok": True,
        "target_class_id": class_id,
        "target_name": target_name,
        "message": f"Target changed to {target_name}",
    })


# ============================================================
# AUTO SCAN ROUTES
# ============================================================

@app.route("/scan/start")
def start_auto_scan():
    if not esp32_client.ESP32_IP:
        return jsonify({
            "ok": False,
            "tracking_enabled": False,
            "auto_scan_enabled": False,
            "message": "ESP32 IP is not set. Open ESP32 web page and press Auto Scan again.",
            "telegram": get_telegram_status(),
        }), 400

    angles = read_esp32_angles()

    with state_lock:
        if angles is not None:
            state.pan, state.tilt = angles

        state.pan = max(SCAN_PAN_MIN, min(SCAN_PAN_MAX, state.pan))

        state.tracking_enabled = True
        state.auto_scan_enabled = True

        state.security_enabled = False
        state.security_alert_active = False

        state.current_mode = "scan"

        state.scan_direction = 1
        state.last_scan_send = 0.0
        state.last_error = ""
        state.message = "Auto scan started"

        state.smooth_error_x = 0.0
        state.smooth_error_y = 0.0

        state.telegram_start_sent = False
        state.telegram_scan_sent = False
        state.telegram_stop_sent = False

        state.telegram_last_detection_time = 0.0
        state.telegram_detection_photos_sent = 0
        state.telegram_last_detection_object = ""
        state.telegram_last_detection_confidence = 0.0
        state.telegram_target_visible = False
        state.telegram_target_lost_since = 0.0

        state.target_pan = state.pan
        state.target_tilt = state.tilt

        pan = state.pan
        tilt = state.tilt

        target_class_id = state.target_class_id
        target_name = state.target_class_name

    send_esp32_angles(pan, tilt)
    ensure_tracker_thread()

    telegram_ok = send_scan_started(
        target_name=target_name,
        esp32_ip=esp32_client.ESP32_IP,
        pan=pan,
        tilt=tilt,
    )

    with state_lock:
        state.telegram_scan_sent = telegram_ok

        if telegram_ok:
            state.message = "Auto scan started. Telegram message sent."
        else:
            state.message = "Auto scan started. Telegram message failed."

    return jsonify({
        "ok": True,
        "tracking_enabled": True,
        "auto_scan_enabled": True,
        "security_enabled": False,
        "telegram_scan_sent": telegram_ok,
        "telegram": get_telegram_status(),
        "scan_pan_min": SCAN_PAN_MIN,
        "scan_pan_max": SCAN_PAN_MAX,
        "target_class_id": target_class_id,
        "target_name": target_name,
        "message": "Auto scan started",
    })


@app.route("/scan/stop")
def stop_auto_scan():
    with state_lock:
        state.auto_scan_enabled = False
        state.message = "Auto scan stopped"

        tracking_enabled = state.tracking_enabled

    return jsonify({
        "ok": True,
        "tracking_enabled": tracking_enabled,
        "auto_scan_enabled": False,
        "message": "Auto scan stopped",
    })


# ============================================================
# STOP / CENTER / SYNC
# ============================================================

@app.route("/stop")
def stop_tracking():
    with state_lock:
        target_name = state.target_class_name
        mode = state.current_mode
        photos_sent = state.telegram_detection_photos_sent

        state.tracking_enabled = False
        state.auto_scan_enabled = False

        state.security_enabled = False
        state.security_alert_active = False

        state.current_mode = "idle"
        state.message = "Tracking stopped"

    telegram_ok = send_tracking_stopped(
        target_name=target_name,
        mode=mode,
        photos_sent=photos_sent,
    )

    with state_lock:
        state.telegram_stop_sent = telegram_ok

        if telegram_ok:
            state.message = "Tracking stopped. Telegram message sent."
        else:
            state.message = "Tracking stopped. Telegram message failed."

    return jsonify({
        "ok": True,
        "tracking_enabled": False,
        "auto_scan_enabled": False,
        "security_enabled": False,
        "telegram_stop_sent": telegram_ok,
        "telegram": get_telegram_status(),
        "message": "Tracking stopped",
    })


@app.route("/center")
def center_camera():
    ok = send_esp32_angles(START_PAN, START_TILT)

    if ok:
        with state_lock:
            state.pan = START_PAN
            state.tilt = START_TILT

            state.target_pan = START_PAN
            state.target_tilt = START_TILT

            state.error_x = 0
            state.error_y = 0

            state.smooth_error_x = 0.0
            state.smooth_error_y = 0.0

            state.message = "Centered"

    return jsonify({
        "ok": ok,
        "pan": START_PAN,
        "tilt": START_TILT,
        "message": "Centered" if ok else "Center command failed",
    })


@app.route("/sync")
def sync_angles():
    angles = read_esp32_angles()

    if angles is None:
        return jsonify({
            "ok": False,
            "message": "Could not read ESP32 angles",
        })

    pan, tilt = angles

    with state_lock:
        state.pan = pan
        state.tilt = tilt

        state.target_pan = pan
        state.target_tilt = tilt

        state.message = "Angles synced from ESP32"

    return jsonify({
        "ok": True,
        "pan": pan,
        "tilt": tilt,
        "message": "Angles synced from ESP32",
    })


# ============================================================
# STATUS
# ============================================================

@app.route("/status")
def status():
    with state_lock:
        data = asdict(state)

    now = time.time()

    if data["last_detection_time"] > 0:
        data["last_detection_age_sec"] = round(now - data["last_detection_time"], 2)
    else:
        data["last_detection_age_sec"] = None

    if data["last_frame_time"] > 0:
        data["last_frame_age_sec"] = round(now - data["last_frame_time"], 2)
    else:
        data["last_frame_age_sec"] = None

    data["pan"] = round(data["pan"], 2)
    data["tilt"] = round(data["tilt"], 2)
    data["fps"] = round(data["fps"], 2)

    data["smooth_error_x"] = round(data["smooth_error_x"], 2)
    data["smooth_error_y"] = round(data["smooth_error_y"], 2)

    data["esp32_ip"] = esp32_client.ESP32_IP

    data["capture_interval"] = CAPTURE_INTERVAL
    data["model"] = YOLO_MODEL

    data["ema_alpha"] = EMA_ALPHA
    data["lerp"] = LERP

    data["scan_pan_min"] = SCAN_PAN_MIN
    data["scan_pan_max"] = SCAN_PAN_MAX

    data["available_targets"] = TARGET_CLASSES

    data["telegram"] = get_telegram_status()
    data["telegram_detection_interval"] = TELEGRAM_DETECTION_INTERVAL

    return jsonify(data)


# ============================================================
# TELEGRAM ROUTES
# ============================================================

@app.route("/telegram/test")
def telegram_test():
    ok = send_telegram_test()

    return jsonify({
        "ok": ok,
        "telegram": get_telegram_status(),
        "message": "Telegram test sent" if ok else "Telegram test failed",
    })


# ============================================================
# SECURITY ROUTES
# ============================================================

@app.route("/security/test-start")
def security_test_start_message():
    with state_lock:
        target_name = state.target_class_name
        pan = state.pan
        tilt = state.tilt

    ok = send_security_started(
        target_name=target_name,
        esp32_ip=esp32_client.ESP32_IP or "not set",
        pan=pan,
        tilt=tilt,
    )

    return jsonify({
        "ok": ok,
        "telegram": get_telegram_status(),
        "message": "Security start test sent" if ok else "Security start test failed",
    })


@app.route("/security/start")
def start_security():
    if not esp32_client.ESP32_IP:
        return jsonify({
            "ok": False,
            "security_enabled": False,
            "message": "ESP32 IP is not set. Open ESP32 web page and start security again.",
            "telegram": get_telegram_status(),
        }), 400

    angles = read_esp32_angles()

    with state_lock:
        if angles is not None:
            state.pan, state.tilt = angles

        state.pan = max(SCAN_PAN_MIN, min(SCAN_PAN_MAX, state.pan))

        state.tracking_enabled = True
        state.auto_scan_enabled = True
        state.security_enabled = True
        state.security_alert_active = False

        state.security_last_alert_time = 0.0
        state.security_last_alert_object = ""
        state.security_last_alert_confidence = 0.0
        state.security_start_telegram_sent = False
        state.security_stop_telegram_sent = False

        state.scan_direction = 1
        state.last_scan_send = 0.0
        state.last_error = ""
        state.message = "Security mode started"

        state.smooth_error_x = 0.0
        state.smooth_error_y = 0.0

        state.target_pan = state.pan
        state.target_tilt = state.tilt

        pan = state.pan
        tilt = state.tilt

        target_class_id = state.target_class_id
        target_name = state.target_class_name

    send_esp32_angles(pan, tilt)
    ensure_tracker_thread()

    telegram_ok = send_security_started(
        target_name=target_name,
        esp32_ip=esp32_client.ESP32_IP,
        pan=pan,
        tilt=tilt,
    )

    with state_lock:
        state.security_start_telegram_sent = telegram_ok

        if telegram_ok:
            state.message = "Security mode started. Telegram start message sent."
        else:
            state.message = "Security mode started. Telegram start message failed."

    return jsonify({
        "ok": True,
        "security_enabled": True,
        "tracking_enabled": True,
        "auto_scan_enabled": True,
        "telegram_start_sent": telegram_ok,
        "telegram": get_telegram_status(),
        "target_class_id": target_class_id,
        "target_name": target_name,
        "message": "Security mode started",
    })


@app.route("/security/stop")
def stop_security():
    with state_lock:
        target_name = state.target_class_name
        alerts_sent = state.security_alerts_sent

        state.security_enabled = False
        state.security_alert_active = False
        state.auto_scan_enabled = False
        state.tracking_enabled = False

        state.message = "Security mode stopped"

    telegram_ok = send_security_stopped(
        target_name=target_name,
        alerts_sent=alerts_sent,
    )

    with state_lock:
        state.security_stop_telegram_sent = telegram_ok

        if telegram_ok:
            state.message = "Security mode stopped. Telegram stop message sent."
        else:
            state.message = "Security mode stopped. Telegram stop message failed."

    return jsonify({
        "ok": True,
        "security_enabled": False,
        "tracking_enabled": False,
        "auto_scan_enabled": False,
        "telegram_stop_sent": telegram_ok,
        "telegram": get_telegram_status(),
        "message": "Security mode stopped",
    })


@app.route("/security/status")
def security_status():
    with state_lock:
        data = {
            "ok": True,

            "security_enabled": state.security_enabled,
            "security_alert_active": state.security_alert_active,
            "security_alerts_sent": state.security_alerts_sent,
            "security_last_alert_object": state.security_last_alert_object,
            "security_last_alert_confidence": round(state.security_last_alert_confidence, 2),
            "security_start_telegram_sent": state.security_start_telegram_sent,
            "security_stop_telegram_sent": state.security_stop_telegram_sent,

            "tracking_enabled": state.tracking_enabled,
            "auto_scan_enabled": state.auto_scan_enabled,

            "target_class_id": state.target_class_id,
            "target_class_name": state.target_class_name,

            "message": state.message,

            "telegram": get_telegram_status(),
        }

    return jsonify(data)