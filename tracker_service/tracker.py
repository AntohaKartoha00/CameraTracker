import time
import threading
from typing import Optional

import cv2
import numpy as np
from ultralytics import YOLO

import esp32_client

from config import (
    YOLO_MODEL,
    YOLO_IMAGE_SIZE,
    CONFIDENCE,
    CAPTURE_INTERVAL,

    START_PAN,
    START_TILT,

    PAN_MIN,
    PAN_MAX,
    TILT_MIN,
    TILT_MAX,

    SCAN_PAN_MIN,
    SCAN_PAN_MAX,
    SCAN_STEP,
    SCAN_SEND_INTERVAL,

    DEAD_ZONE_X,
    DEAD_ZONE_Y,

    SERVO_SEND_INTERVAL,

    MIN_STEP,
    MAX_STEP_PAN,
    MAX_STEP_TILT,

    KP_PAN,
    KP_TILT,

    PAN_DIRECTION,
    TILT_DIRECTION,

    EMA_ALPHA,

    TRACKING_MICRO_STEP_PAN,
    TRACKING_MICRO_STEP_TILT,

    DEBUG_VIEW,

    SECURITY_ALERT_COOLDOWN,
    SECURITY_TARGET_LOST_TIMEOUT,

    TELEGRAM_DETECTION_INTERVAL,
    TELEGRAM_TARGET_LOST_GRACE,
)

from state import state, state_lock, set_message
from detection import find_best_target
from esp32_client import (
    fetch_frame,
    send_esp32_angles,
)
from telegram_bot import (
    send_detection_photo_async,
    send_guard_alert,
)


tracker_thread: Optional[threading.Thread] = None
stop_event = threading.Event()


# ============================================================
# BASIC HELPERS
# ============================================================

def clamp(value: float, min_value: float, max_value: float) -> float:
    return max(min_value, min(max_value, value))


def clamp_pan(value: float) -> float:
    return clamp(value, PAN_MIN, PAN_MAX)


def clamp_tilt(value: float) -> float:
    return clamp(value, TILT_MIN, TILT_MAX)


def lerp(current: float, target: float, t: float) -> float:
    return current + t * (target - current)


def move_angle_toward(current: float, target: float, max_step: float) -> float:
    diff = target - current

    if abs(diff) <= max_step:
        return target

    if diff > 0:
        return current + max_step

    return current - max_step


def calculate_axis_step(
    error: float,
    dead_zone: int,
    kp: float,
    min_step: float,
    max_step: float,
) -> float:
    abs_error = abs(error)

    if abs_error <= dead_zone:
        return 0.0

    step = abs_error * kp

    if min_step > 0.0:
        step = max(step, min_step)

    step = min(step, max_step)

    return step if error > 0 else -step


# ============================================================
# AUTO SCAN
# ============================================================

def perform_auto_scan() -> None:
    now = time.time()

    with state_lock:
        if not state.auto_scan_enabled:
            return

        if now - state.last_scan_send < SCAN_SEND_INTERVAL:
            return

        current_pan = state.pan
        current_tilt = state.tilt
        direction = state.scan_direction

        next_pan = current_pan + direction * SCAN_STEP

        if next_pan >= SCAN_PAN_MAX:
            next_pan = SCAN_PAN_MAX
            direction = -1

        elif next_pan <= SCAN_PAN_MIN:
            next_pan = SCAN_PAN_MIN
            direction = 1

    ok = send_esp32_angles(next_pan, current_tilt)

    if ok:
        with state_lock:
            state.pan = next_pan
            state.tilt = current_tilt
            state.scan_direction = direction
            state.last_scan_send = now
            state.last_servo_send = now
            target_name = state.target_class_name

        set_message(f"Auto scan | searching for {target_name} | pan={next_pan:.1f}")

    else:
        set_message("Auto scan command failed")


# ============================================================
# TELEGRAM / SECURITY HELPERS
# ============================================================

def handle_security_detection(frame, confidence: float) -> None:
    now = time.time()

    with state_lock:
        if not state.security_enabled:
            return

        target_name = state.target_class_name
        last_alert_time = state.security_last_alert_time

        if now - last_alert_time < SECURITY_ALERT_COOLDOWN:
            state.security_alert_active = True
            return

        state.security_last_alert_time = now
        state.security_alert_active = True
        state.security_alerts_sent += 1
        state.security_last_alert_object = target_name
        state.security_last_alert_confidence = confidence

    extra_text = (
        f"Mode: Security\n"
        f"ESP32: {esp32_client.ESP32_IP}"
    )

    ok = send_guard_alert(
        object_name=target_name,
        confidence=confidence,
        frame=frame,
        extra_text=extra_text,
    )

    if ok:
        set_message(f"Security alert sent: {target_name} conf={confidence:.2f}")
    else:
        set_message("Security alert failed")


def handle_telegram_detection(frame, confidence: float) -> None:
    now = time.time()

    with state_lock:
        if not state.tracking_enabled:
            return

        target_name = state.target_class_name
        mode = state.current_mode

        last_photo_time = state.telegram_last_detection_time
        target_visible = state.telegram_target_visible

        pan = state.pan
        tilt = state.tilt

        first_detection = not target_visible

        if first_detection:
            should_send_photo = True
        else:
            should_send_photo = now - last_photo_time >= TELEGRAM_DETECTION_INTERVAL

        state.telegram_target_visible = True
        state.telegram_target_lost_since = 0.0

        if not should_send_photo:
            return

        state.telegram_last_detection_time = now
        state.telegram_detection_photos_sent += 1
        state.telegram_last_detection_object = target_name
        state.telegram_last_detection_confidence = confidence

    ok = send_detection_photo_async(
        object_name=target_name,
        mode=mode,
        confidence=confidence,
        frame=frame,
        esp32_ip=esp32_client.ESP32_IP,
        pan=pan,
        tilt=tilt,
    )

    if ok:
        if first_detection:
            set_message(f"Telegram first detection photo queued: {target_name} conf={confidence:.2f}")
        else:
            set_message(f"Telegram interval photo queued: {target_name} conf={confidence:.2f}")
    else:
        set_message("Telegram detection photo queue failed")


def handle_security_target_lost() -> None:
    now = time.time()

    with state_lock:
        if not state.security_enabled:
            return

        if not state.tracking_enabled:
            return

        if state.auto_scan_enabled:
            return

        last_detection = state.last_detection_time

        if last_detection <= 0:
            return

        lost_time = now - last_detection

        if lost_time < SECURITY_TARGET_LOST_TIMEOUT:
            return

        state.auto_scan_enabled = True
        state.security_alert_active = False
        state.smooth_error_x = 0.0
        state.smooth_error_y = 0.0
        state.message = "Security: target lost, returning to scan"


# ============================================================
# SERVO TRACKING
# ============================================================

def update_servo_from_error(error_x: int, error_y: int) -> None:
    now = time.time()

    with state_lock:
        current_pan = state.pan
        current_tilt = state.tilt

        target_pan = state.target_pan
        target_tilt = state.target_tilt

        last_send = state.last_servo_send

        state.smooth_error_x = (
            EMA_ALPHA * error_x + (1.0 - EMA_ALPHA) * state.smooth_error_x
        )

        state.smooth_error_y = (
            EMA_ALPHA * error_y + (1.0 - EMA_ALPHA) * state.smooth_error_y
        )

        s_err_x = state.smooth_error_x
        s_err_y = state.smooth_error_y

    if now - last_send < SERVO_SEND_INTERVAL:
        return

    pan_step = calculate_axis_step(
        error=s_err_x,
        dead_zone=DEAD_ZONE_X,
        kp=KP_PAN,
        min_step=MIN_STEP,
        max_step=MAX_STEP_PAN,
    )

    tilt_step = calculate_axis_step(
        error=s_err_y,
        dead_zone=DEAD_ZONE_Y,
        kp=KP_TILT,
        min_step=MIN_STEP,
        max_step=MAX_STEP_TILT,
    )

    if pan_step == 0.0 and tilt_step == 0.0:
        set_message("Object centered")
        return

    target_pan = clamp_pan(target_pan + PAN_DIRECTION * pan_step)
    target_tilt = clamp_tilt(target_tilt + TILT_DIRECTION * tilt_step)

    new_pan = move_angle_toward(
        current=current_pan,
        target=target_pan,
        max_step=TRACKING_MICRO_STEP_PAN,
    )

    new_tilt = move_angle_toward(
        current=current_tilt,
        target=target_tilt,
        max_step=TRACKING_MICRO_STEP_TILT,
    )

    ok = send_esp32_angles(new_pan, new_tilt)

    if ok:
        with state_lock:
            state.pan = new_pan
            state.tilt = new_tilt
            state.target_pan = target_pan
            state.target_tilt = target_tilt
            state.last_servo_send = now

        set_message(
            f"Tracking smooth | smooth_err=({s_err_x:.1f},{s_err_y:.1f}) "
            f"target=({target_pan:.1f},{target_tilt:.1f}) "
            f"angle=({new_pan:.1f},{new_tilt:.1f})"
        )

    else:
        set_message("ESP32 command failed")


# ============================================================
# TRACKER LOOP
# ============================================================

def tracker_loop() -> None:
    global stop_event

    with state_lock:
        state.tracker_running = True
        state.message = "Loading YOLO model"
        state.last_error = ""

    print("[TRACKER] Loading YOLO model...")
    model = YOLO(YOLO_MODEL)

    print("[TRACKER] Warming up YOLO...")
    dummy = np.zeros((480, 640, 3), dtype=np.uint8)
    model(dummy, verbose=False, imgsz=YOLO_IMAGE_SIZE)

    print("[TRACKER] Ready")
    set_message("Ready")

    fps_counter = 0
    fps_timer = time.time()
    last_capture_time = 0.0

    while not stop_event.is_set():
        with state_lock:
            enabled = state.tracking_enabled

        if not enabled:
            set_message("Tracking OFF")
            time.sleep(0.1)
            continue

        now = time.time()
        elapsed_since_capture = now - last_capture_time

        if elapsed_since_capture < CAPTURE_INTERVAL:
            time.sleep(CAPTURE_INTERVAL - elapsed_since_capture)

        last_capture_time = time.time()

        frame = fetch_frame()

        if frame is None:
            time.sleep(0.05)
            continue

        frame_h, frame_w = frame.shape[:2]

        frame_center_x = frame_w // 2
        frame_center_y = frame_h // 2

        results = model(
            frame,
            conf=CONFIDENCE,
            verbose=False,
            imgsz=YOLO_IMAGE_SIZE,
        )

        target_box = find_best_target(results)

        if target_box is None:
            with state_lock:
                target_name = state.target_class_name

            set_message(f"{target_name} not found")

            with state_lock:
                state.error_x = 0
                state.error_y = 0

                state.smooth_error_x *= 0.8
                state.smooth_error_y *= 0.8

                now_lost = time.time()

                if state.telegram_target_visible:
                    if state.telegram_target_lost_since <= 0:
                        state.telegram_target_lost_since = now_lost

                    else:
                        lost_duration = now_lost - state.telegram_target_lost_since

                        if lost_duration >= TELEGRAM_TARGET_LOST_GRACE:
                            state.telegram_target_visible = False
                            state.telegram_target_lost_since = 0.0

            perform_auto_scan()
            handle_security_target_lost()

            if DEBUG_VIEW:
                cv2.imshow("ESP32 YOLO Tracker", frame)
                cv2.waitKey(1)

            continue

        x1, y1, x2, y2, confidence = target_box

        target_center_x = (x1 + x2) // 2
        target_center_y = (y1 + y2) // 2

        error_x = frame_center_x - target_center_x
        error_y = frame_center_y - target_center_y

        with state_lock:
            state.error_x = int(error_x)
            state.error_y = int(error_y)

            state.last_detection_time = time.time()

            security_enabled = state.security_enabled

            if state.auto_scan_enabled:
                state.auto_scan_enabled = False
                state.current_mode = "tracking"
                state.message = "Target found. Auto scan stopped. Tracking started."

        handle_telegram_detection(frame, confidence)

        if security_enabled:
            handle_security_detection(frame, confidence)

        update_servo_from_error(error_x, error_y)

        fps_counter += 1
        fps_elapsed = time.time() - fps_timer

        if fps_elapsed >= 1.0:
            with state_lock:
                state.fps = fps_counter / fps_elapsed

            fps_counter = 0
            fps_timer = time.time()

        if DEBUG_VIEW:
            debug_frame = frame.copy()

            cv2.rectangle(
                debug_frame,
                (x1, y1),
                (x2, y2),
                (0, 255, 0),
                2,
            )

            cv2.circle(
                debug_frame,
                (frame_center_x, frame_center_y),
                5,
                (255, 0, 0),
                -1,
            )

            cv2.circle(
                debug_frame,
                (target_center_x, target_center_y),
                5,
                (0, 255, 0),
                -1,
            )

            cv2.line(
                debug_frame,
                (frame_center_x, frame_center_y),
                (target_center_x, target_center_y),
                (0, 255, 255),
                2,
            )

            with state_lock:
                text = (
                    f"pan={state.pan:.1f} tilt={state.tilt:.1f} "
                    f"err=({state.error_x},{state.error_y}) "
                    f"smooth=({state.smooth_error_x:.1f},{state.smooth_error_y:.1f}) "
                    f"fps={state.fps:.1f}"
                )

            cv2.putText(
                debug_frame,
                text,
                (10, 30),
                cv2.FONT_HERSHEY_SIMPLEX,
                0.6,
                (255, 255, 255),
                2,
            )

            cv2.imshow("ESP32 YOLO Tracker", debug_frame)

            if cv2.waitKey(1) & 0xFF == ord("q"):
                with state_lock:
                    state.tracking_enabled = False

    if DEBUG_VIEW:
        cv2.destroyAllWindows()

    with state_lock:
        state.tracker_running = False
        state.tracking_enabled = False
        state.message = "Tracker stopped"

    print("[TRACKER] Stopped")


def ensure_tracker_thread() -> None:
    global tracker_thread
    global stop_event

    if tracker_thread is not None and tracker_thread.is_alive():
        return

    stop_event.clear()

    tracker_thread = threading.Thread(
        target=tracker_loop,
        daemon=True,
    )

    tracker_thread.start()