from datetime import datetime
from typing import Optional
import threading

import cv2
import requests

from telegram_config import (
    TELEGRAM_BOT_TOKEN,
    TELEGRAM_CHAT_ID,
    TELEGRAM_ENABLED,
    REQUEST_TIMEOUT_MESSAGE,
    REQUEST_TIMEOUT_PHOTO,
    TELEGRAM_PHOTO_MAX_WIDTH,
    TELEGRAM_JPEG_QUALITY,
)


# ============================================================
# TELEGRAM HELPERS
# ============================================================

def is_telegram_configured() -> bool:
    return bool(
        TELEGRAM_ENABLED
        and TELEGRAM_BOT_TOKEN
        and TELEGRAM_CHAT_ID
        and TELEGRAM_BOT_TOKEN != "ВСТАВ_СЮДИ_ТВІЙ_BOT_TOKEN"
        and TELEGRAM_CHAT_ID != "ВСТАВ_СЮДИ_ТВІЙ_CHAT_ID"
    )


def get_telegram_status() -> dict:
    return {
        "enabled": TELEGRAM_ENABLED,
        "configured": is_telegram_configured(),
        "token_set": bool(TELEGRAM_BOT_TOKEN),
        "chat_id_set": bool(TELEGRAM_CHAT_ID),
    }


def send_telegram_message(text: str) -> bool:
    if not is_telegram_configured():
        print("[TELEGRAM] Not configured")
        return False

    try:
        url = f"https://api.telegram.org/bot{TELEGRAM_BOT_TOKEN}/sendMessage"

        response = requests.post(
            url,
            data={
                "chat_id": TELEGRAM_CHAT_ID,
                "text": text,
            },
            timeout=REQUEST_TIMEOUT_MESSAGE,
        )

        if not response.ok:
            print("[TELEGRAM] sendMessage failed:", response.status_code, response.text)
            return False

        print("[TELEGRAM] Message sent")
        return True

    except Exception as error:
        print("[TELEGRAM] sendMessage error:", error)
        return False


def prepare_telegram_frame(frame):
    if frame is None:
        return None

    h, w = frame.shape[:2]

    if w > TELEGRAM_PHOTO_MAX_WIDTH:
        scale = TELEGRAM_PHOTO_MAX_WIDTH / float(w)

        new_w = int(w * scale)
        new_h = int(h * scale)

        frame = cv2.resize(
            frame,
            (new_w, new_h),
            interpolation=cv2.INTER_AREA,
        )

    return frame


def send_telegram_photo(frame, caption: str = "") -> bool:
    if not is_telegram_configured():
        print("[TELEGRAM] Not configured")
        return False

    if frame is None:
        print("[TELEGRAM] Frame is None")
        return False

    try:
        frame = prepare_telegram_frame(frame)

        encode_params = [
            int(cv2.IMWRITE_JPEG_QUALITY),
            TELEGRAM_JPEG_QUALITY,
        ]

        ok, encoded = cv2.imencode(".jpg", frame, encode_params)

        if not ok:
            print("[TELEGRAM] Could not encode frame")
            return False

        url = f"https://api.telegram.org/bot{TELEGRAM_BOT_TOKEN}/sendPhoto"

        files = {
            "photo": ("alert.jpg", encoded.tobytes(), "image/jpeg"),
        }

        data = {
            "chat_id": TELEGRAM_CHAT_ID,
            "caption": caption,
        }

        response = requests.post(
            url,
            data=data,
            files=files,
            timeout=REQUEST_TIMEOUT_PHOTO,
        )

        if not response.ok:
            print("[TELEGRAM] sendPhoto failed:", response.status_code, response.text)
            return False

        print("[TELEGRAM] Photo sent")
        return True

    except Exception as error:
        print("[TELEGRAM] sendPhoto error:", error)
        return False


# ============================================================
# READY MESSAGES
# ============================================================

def send_telegram_test() -> bool:
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")

    return send_telegram_message(
        "✅ ESP32 Camera Telegram test\n"
        f"Time: {now}"
    )


def send_tracking_started(
    target_name: str,
    esp32_ip: str,
    pan: float,
    tilt: float,
) -> bool:
    return send_telegram_message(
        "🟢 Почато автоматичне стеження\n"
        f"Target: {target_name}\n"
        f"ESP32: {esp32_ip}\n"
        f"Pan/Tilt: {pan:.1f} / {tilt:.1f}"
    )


def send_scan_started(
    target_name: str,
    esp32_ip: str,
    pan: float,
    tilt: float,
) -> bool:
    return send_telegram_message(
        "🔍 Почато автосканування\n"
        f"Target: {target_name}\n"
        f"ESP32: {esp32_ip}\n"
        f"Pan/Tilt: {pan:.1f} / {tilt:.1f}"
    )


def send_tracking_stopped(
    target_name: str,
    mode: str,
    photos_sent: int,
) -> bool:
    return send_telegram_message(
        "🔴 Автоматичне керування зупинено\n"
        f"Last mode: {mode}\n"
        f"Target: {target_name}\n"
        f"Photos sent: {photos_sent}"
    )


def send_security_started(
    target_name: str,
    esp32_ip: str,
    pan: float,
    tilt: float,
) -> bool:
    return send_telegram_message(
        "🛡️ Режим охорони увімкнено\n"
        f"Target: {target_name}\n"
        "Mode: Auto Scan\n"
        f"ESP32: {esp32_ip}\n"
        f"Pan/Tilt: {pan:.1f} / {tilt:.1f}"
    )


def send_security_stopped(
    target_name: str,
    alerts_sent: int,
) -> bool:
    return send_telegram_message(
        "🛑 Режим охорони вимкнено\n"
        f"Target: {target_name}\n"
        f"Alerts sent: {alerts_sent}"
    )


def send_detection_photo(
    object_name: str,
    mode: str,
    confidence: Optional[float] = None,
    frame=None,
    esp32_ip: str = "",
    pan: Optional[float] = None,
    tilt: Optional[float] = None,
) -> bool:
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")

    caption = (
        "📸 Об'єкт виявлено\n"
        f"Object: {object_name}\n"
        f"Mode: {mode}\n"
        f"Time: {now}"
    )

    if confidence is not None:
        caption += f"\nConfidence: {confidence:.2f}"

    if esp32_ip:
        caption += f"\nESP32: {esp32_ip}"

    if pan is not None and tilt is not None:
        caption += f"\nPan/Tilt: {pan:.1f} / {tilt:.1f}"

    if frame is not None:
        return send_telegram_photo(frame, caption)

    return send_telegram_message(caption)


def send_detection_photo_async(
    object_name: str,
    mode: str,
    confidence: Optional[float] = None,
    frame=None,
    esp32_ip: str = "",
    pan: Optional[float] = None,
    tilt: Optional[float] = None,
) -> bool:
    if frame is None:
        return False

    frame_copy = frame.copy()

    thread = threading.Thread(
        target=send_detection_photo,
        kwargs={
            "object_name": object_name,
            "mode": mode,
            "confidence": confidence,
            "frame": frame_copy,
            "esp32_ip": esp32_ip,
            "pan": pan,
            "tilt": tilt,
        },
        daemon=True,
    )

    thread.start()

    return True


def send_guard_alert(
    object_name: str,
    confidence: Optional[float] = None,
    frame=None,
    extra_text: str = "",
) -> bool:
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")

    caption = (
        "🚨 Охорона: виявлено об'єкт\n"
        f"Object: {object_name}\n"
        f"Time: {now}"
    )

    if confidence is not None:
        caption += f"\nConfidence: {confidence:.2f}"

    if extra_text:
        caption += f"\n{extra_text}"

    if frame is not None:
        return send_telegram_photo(frame, caption)

    return send_telegram_message(caption)


if __name__ == "__main__":
    print("Telegram status:", get_telegram_status())

    ok = send_telegram_test()

    if ok:
        print("Telegram test sent")
    else:
        print("Telegram test failed")