from routes import app
from config import SERVICE_HOST, SERVICE_PORT


if __name__ == "__main__":
    print("===================================")
    print("ESP32 YOLO Tracker Service")
    print("===================================")
    print(f"Server running on http://{SERVICE_HOST}:{SERVICE_PORT}")
    print("")

    app.run(
        host=SERVICE_HOST,
        port=SERVICE_PORT,
        debug=False,
        threaded=True,
    )