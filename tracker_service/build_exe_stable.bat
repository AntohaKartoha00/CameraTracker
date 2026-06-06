@echo off
chcp 65001 > nul
cd /d "%~dp0"

echo ===================================
echo Building stable ESP32 YOLO Service
echo ===================================
echo.
echo Current folder:
cd
echo.

set "PY_CMD=py"

%PY_CMD% --version >nul 2>nul

if errorlevel 1 (
    set "PY_CMD=python"
    python --version >nul 2>nul
)

%PY_CMD% --version >nul 2>nul

if errorlevel 1 (
    echo ERROR: Python не знайдено.
    echo.
    echo Відкрий цей файл через термінал PyCharm
    echo або перевстанови Python з галочкою Add Python to PATH.
    echo.
    pause
    exit /b 1
)

echo Python found:
%PY_CMD% --version
echo.

echo Checking project files...

if not exist main.py (
    echo ERROR: main.py не знайдено.
    echo build_exe_stable.bat має лежати в папці vision_service.
    pause
    exit /b 1
)

if not exist config.py (
    echo ERROR: config.py не знайдено.
    pause
    exit /b 1
)

if not exist routes.py (
    echo ERROR: routes.py не знайдено.
    pause
    exit /b 1
)

if not exist tracker.py (
    echo ERROR: tracker.py не знайдено.
    pause
    exit /b 1
)

if not exist telegram_bot.py (
    echo ERROR: telegram_bot.py не знайдено.
    pause
    exit /b 1
)

if not exist requirements.txt (
    echo ERROR: requirements.txt не знайдено.
    pause
    exit /b 1
)

if not exist yolov8n.pt (
    echo ERROR: yolov8n.pt не знайдено.
    echo Поклади yolov8n.pt у цю ж папку.
    pause
    exit /b 1
)

echo OK: project files found.
echo.

echo Installing dependencies...
%PY_CMD% -m pip install --upgrade pip
%PY_CMD% -m pip install -r requirements.txt
%PY_CMD% -m pip install pyinstaller

if errorlevel 1 (
    echo.
    echo ERROR: Не вдалося встановити залежності.
    pause
    exit /b 1
)

echo.
echo Cleaning old build files...

if exist build rmdir /s /q build
if exist dist rmdir /s /q dist
if exist ESP32_YOLO_Service.spec del ESP32_YOLO_Service.spec

echo.
echo Building stable onedir EXE...

%PY_CMD% -m PyInstaller ^
  --noconfirm ^
  --clean ^
  --onedir ^
  --console ^
  --name ESP32_YOLO_Service ^
  --add-data "yolov8n.pt;." ^
  --collect-all ultralytics ^
  --collect-all torch ^
  --collect-all torchvision ^
  --collect-all cv2 ^
  --copy-metadata ultralytics ^
  --copy-metadata torch ^
  --copy-metadata torchvision ^
  main.py

if errorlevel 1 (
    echo.
    echo ERROR: Збірка завершилась з помилкою.
    echo Скопіюй останні рядки помилки і надішли мені.
    pause
    exit /b 1
)

if not exist "dist\ESP32_YOLO_Service\ESP32_YOLO_Service.exe" (
    echo.
    echo ERROR: EXE не створено.
    pause
    exit /b 1
)

echo.
echo Creating start file...

(
echo @echo off
echo chcp 65001 ^> nul
echo cd /d "%%~dp0"
echo ESP32_YOLO_Service.exe
echo pause
) > "dist\ESP32_YOLO_Service\start_service.bat"

echo.
echo ===================================
echo Build finished successfully
echo ===================================
echo.
echo Готова програма знаходиться тут:
echo dist\ESP32_YOLO_Service
echo.
echo Запускати:
echo dist\ESP32_YOLO_Service\start_service.bat
echo.
echo Або напряму:
echo dist\ESP32_YOLO_Service\ESP32_YOLO_Service.exe
echo.
echo ВАЖЛИВО:
echo Не перенось один exe окремо. Перенось всю папку ESP32_YOLO_Service.
echo.
pause