import threading
from dataclasses import dataclass

from config import (
    TARGET_CLASS_ID,
    TARGET_CLASS_NAME,
    START_PAN,
    START_TILT,
)


state_lock = threading.Lock()


@dataclass
class TrackerState:
    tracking_enabled: bool = False
    tracker_running: bool = False
    auto_scan_enabled: bool = False

    security_enabled: bool = False
    security_alert_active: bool = False
    security_last_alert_time: float = 0.0
    security_alerts_sent: int = 0
    security_last_alert_object: str = ""
    security_last_alert_confidence: float = 0.0
    security_start_telegram_sent: bool = False
    security_stop_telegram_sent: bool = False

    current_mode: str = "idle"

    telegram_start_sent: bool = False
    telegram_scan_sent: bool = False
    telegram_stop_sent: bool = False

    telegram_last_detection_time: float = 0.0
    telegram_detection_photos_sent: int = 0
    telegram_last_detection_object: str = ""
    telegram_last_detection_confidence: float = 0.0
    telegram_target_visible: bool = False
    telegram_target_lost_since: float = 0.0

    target_class_id: int = TARGET_CLASS_ID
    target_class_name: str = TARGET_CLASS_NAME

    scan_direction: int = 1
    last_scan_send: float = 0.0

    pan: float = START_PAN
    tilt: float = START_TILT

    target_pan: float = START_PAN
    target_tilt: float = START_TILT

    fps: float = 0.0

    error_x: int = 0
    error_y: int = 0

    smooth_error_x: float = 0.0
    smooth_error_y: float = 0.0

    last_detection_time: float = 0.0
    last_frame_time: float = 0.0
    last_servo_send: float = 0.0

    frames_received: int = 0
    frames_failed: int = 0

    message: str = "Idle"
    last_error: str = ""


state = TrackerState()


def set_message(message: str, error: str = "") -> None:
    with state_lock:
        state.message = message
        state.last_error = error