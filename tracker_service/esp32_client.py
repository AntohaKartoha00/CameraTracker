from typing import Optional, Tuple

import cv2
import numpy as np
import requests

from config import (
    ESP32_API_KEY,
    CAPTURE_TIMEOUT,
    PAN_MIN,
    PAN_MAX,
    TILT_MIN,
    TILT_MAX,
)
from state import state, state_lock, set_message


ESP32_IP = ""

ESP32_CAPTURE_URL = ""
ESP32_MOVE_URL = ""
ESP32_SERVO_STATUS_URL = ""


def clamp(value: float, min_value: float, max_value: float) -> float:
    return max(min_value, min(max_value, value))


def clamp_pan(value: float) -> float:
    return clamp(value, PAN_MIN, PAN_MAX)


def clamp_tilt(value: float) -> float:
    return clamp(value, TILT_MIN, TILT_MAX)


def set_esp32_ip(ip: str) -> None:
    global ESP32_IP
    global ESP32_CAPTURE_URL
    global ESP32_MOVE_URL
    global ESP32_SERVO_STATUS_URL

    ip = ip.strip()

    if not ip.startswith("http://") and not ip.startswith("https://"):
        ip = "http://" + ip

    ip = ip.rstrip("/")

    ESP32_IP = ip
    ESP32_CAPTURE_URL = f"{ESP32_IP}/capture"
    ESP32_MOVE_URL = f"{ESP32_IP}/move"
    ESP32_SERVO_STATUS_URL = f"{ESP32_IP}/servo-status"

    print("[CONFIG] ESP32 IP updated:")
    print(f"  ESP32_IP:       {ESP32_IP}")
    print(f"  Capture URL:    {ESP32_CAPTURE_URL}")
    print(f"  Move URL:       {ESP32_MOVE_URL}")
    print(f"  Servo status:   {ESP32_SERVO_STATUS_URL}")


def get_esp32_info() -> dict:
    return {
        "esp32_ip": ESP32_IP,
        "capture_url": ESP32_CAPTURE_URL,
        "move_url": ESP32_MOVE_URL,
        "servo_status_url": ESP32_SERVO_STATUS_URL,
    }


def read_esp32_angles() -> Optional[Tuple[float, float]]:
    if not ESP32_SERVO_STATUS_URL:
        return None

    try:
        response = requests.get(
            ESP32_SERVO_STATUS_URL,
            params={
                "key": ESP32_API_KEY,
            },
            timeout=0.5,
            headers={
                "Cache-Control": "no-cache",
            },
        )

        if not response.ok:
            return None

        data = response.json()

        return float(data["pan"]), float(data["tilt"])

    except Exception as error:
        print("[ESP32] read angles error:", error)
        return None


def send_esp32_angles(pan: float, tilt: float) -> bool:
    if not ESP32_MOVE_URL:
        set_message("ESP32 move URL is not set")
        return False

    pan = clamp_pan(pan)
    tilt = clamp_tilt(tilt)

    try:
        response = requests.get(
            ESP32_MOVE_URL,
            params={
                "pan": int(round(pan)),
                "tilt": int(round(tilt)),
                "smooth": 0,
                "key": ESP32_API_KEY,
            },
            timeout=0.35,
            headers={
                "Cache-Control": "no-cache",
            },
        )

        return response.ok

    except Exception as error:
        set_message("ESP32 move request failed", str(error))
        return False


def fetch_frame() -> Optional[np.ndarray]:
    if not ESP32_CAPTURE_URL:
        set_message("ESP32 capture URL is not set")
        return None

    try:
        response = requests.get(
            ESP32_CAPTURE_URL,
            params={
                "key": ESP32_API_KEY,
            },
            timeout=CAPTURE_TIMEOUT,
            headers={
                "Cache-Control": "no-cache",
            },
        )

        if not response.ok:
            with state_lock:
                state.frames_failed += 1

            set_message("Capture failed", f"HTTP {response.status_code}")
            return None

        image_array = np.frombuffer(response.content, dtype=np.uint8)
        frame = cv2.imdecode(image_array, cv2.IMREAD_COLOR)

        if frame is None:
            with state_lock:
                state.frames_failed += 1

            set_message("Capture decode failed", "cv2.imdecode returned None")
            return None

        import time

        with state_lock:
            state.frames_received += 1
            state.last_frame_time = time.time()

        return frame

    except Exception as error:
        with state_lock:
            state.frames_failed += 1

        set_message("Capture request failed", str(error))
        return None