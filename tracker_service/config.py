import os
import sys


def resource_path(relative_path: str) -> str:
    """
    Повертає правильний шлях до файлу як при запуску .py,
    так і після збірки через PyInstaller.
    """
    if hasattr(sys, "_MEIPASS"):
        return os.path.join(sys._MEIPASS, relative_path)

    return os.path.join(os.path.dirname(os.path.abspath(__file__)), relative_path)


# ============================================================
# SERVER CONFIG
# ============================================================

SERVICE_HOST = "0.0.0.0"
SERVICE_PORT = 5000


# ============================================================
# ESP32 CONFIG
# ============================================================

ESP32_API_KEY = "ESP32_CAMERA_API_2026_CHANGE_ME"


# ============================================================
# YOLO CONFIG
# ============================================================

YOLO_MODEL = resource_path("yolov8n.pt")
YOLO_IMAGE_SIZE = 320
CONFIDENCE = 0.45


# ============================================================
# FRAME CAPTURE CONFIG
# ============================================================

CAPTURE_INTERVAL = 0.08
CAPTURE_TIMEOUT = 0.8


# ============================================================
# TARGET CONFIG
# ============================================================

TARGET_CLASS_ID = 0
TARGET_CLASS_NAME = "person"

TARGET_CLASSES = {
    0: "person",
    1: "bicycle",
    2: "car",
    3: "motorcycle",
    4: "airplane",
    5: "bus",
    6: "train",
    7: "truck",
    8: "boat",

    14: "bird",
    15: "cat",
    16: "dog",
    17: "horse",
    18: "sheep",
    19: "cow",
    20: "elephant",
    21: "bear",
    22: "zebra",
    23: "giraffe",
}


# ============================================================
# SERVO CONFIG
# ============================================================

START_PAN = 90.0
START_TILT = 90.0

PAN_MIN = 0.0
PAN_MAX = 180.0

TILT_MIN = 0.0
TILT_MAX = 180.0


# ============================================================
# AUTO SCAN CONFIG
# ============================================================

SCAN_PAN_MIN = 45.0
SCAN_PAN_MAX = 135.0

SCAN_STEP = 1.2
SCAN_SEND_INTERVAL = 0.05


# ============================================================
# TRACKING CONTROL CONFIG
# ============================================================

DEAD_ZONE_X = 10
DEAD_ZONE_Y = 10

SERVO_SEND_INTERVAL = 0.045

MIN_STEP = 0.0

MAX_STEP_PAN = 13.0
MAX_STEP_TILT = 10.0

KP_PAN = 0.115
KP_TILT = 0.100

PAN_DIRECTION = 1
TILT_DIRECTION = -1

EMA_ALPHA = 0.55
LERP = 0.95

TRACKING_MICRO_STEP_PAN = 3.0
TRACKING_MICRO_STEP_TILT = 2.4

DEBUG_VIEW = False


# ============================================================
# SECURITY CONFIG
# ============================================================

SECURITY_ALERT_COOLDOWN = 30.0
SECURITY_TARGET_LOST_TIMEOUT = 10.0


# ============================================================
# TELEGRAM CONFIG FOR TRACKING
# ============================================================

TELEGRAM_DETECTION_INTERVAL = 5.0
TELEGRAM_TARGET_LOST_GRACE = 3.0