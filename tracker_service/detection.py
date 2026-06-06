from typing import Optional, Tuple

from state import state, state_lock


def find_best_target(results) -> Optional[Tuple[int, int, int, int, float]]:
    best_box = None
    best_area = 0.0
    best_confidence = 0.0

    with state_lock:
        target_class_id = state.target_class_id

    boxes = results[0].boxes

    if boxes is None:
        return None

    for box in boxes:
        class_id = int(box.cls[0])

        if class_id != target_class_id:
            continue

        confidence = float(box.conf[0])

        x1, y1, x2, y2 = box.xyxy[0].tolist()

        area = (x2 - x1) * (y2 - y1)

        if area > best_area:
            best_area = area
            best_confidence = confidence

            best_box = (
                int(x1),
                int(y1),
                int(x2),
                int(y2),
                best_confidence,
            )

    return best_box