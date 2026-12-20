# AI Assistant Robot | ESP32 + Groq + Python

A Wi-Fi-connected, push-to-talk mobile robot built around an ESP32. It records a voice request, sends the audio to a Python server running on a computer, transcribes and interprets the request with Groq, speaks the response through an I2S audio amplifier, and can execute basic movement commands through a motor driver.

> **Important project note:** This repository contains the latest available ESP32 firmware and Python server files from the project work, plus setup notes and wiring references. It is a project handover/package, not a claim that every installation has been independently reproduced on a clean computer. Update network settings and calibrate the motors for your own hardware before use.

## Features

- Push-to-talk voice input with an INMP441 I2S microphone.
- ESP32 records mono WAV audio and uploads it over Wi-Fi.
- Python Flask backend receives the audio and calls Groq Whisper (`whisper-large-v3`) for speech-to-text.
- Groq LLM (`openai/gpt-oss-20b`) interprets the request and returns a spoken answer and/or structured movement commands.
- gTTS generates speech; FFmpeg converts/merges the audio into a WAV file for playback.
- ESP32 plays the response through a MAX98357A I2S amplifier and speaker.
- L298N driver controls two DC gear motors.

## System architecture

```mermaid
flowchart TD
    A[Push button] --> B[ESP32 records audio]
    B --> C[Wi-Fi: POST /ask]
    C --> D[Flask server on PC]
    D --> E[Groq Whisper: speech to text]
    E --> F[Groq LLM: intent and command]
    F --> G[JSON response to ESP32]
    F --> H[gTTS + FFmpeg]
    H --> I[GET /answer.wav]
    I --> J[MAX98357A + speaker]
    G --> K[L298N + DC motors]
```

The ESP32 and the computer running the Python server must be connected to the same local network. The ESP32 does **not** call the Groq API directly; the PC server does.

## Repository contents

```text
AI-Assistant-Robot/
├── firmware/
│   └── esp32_ai_robot/
│       └── esp32_ai_robot.ino
├── server/
│   ├── server_robot.py
│   └── requirements.txt
├── docs/
│   ├── HARDWARE_AND_WIRING.md
│   └── images/
│       ├── power_wiring_diagram.png
│       ├── system_overview.png
│       └── project_architecture.png
├── .env.example
├── .gitignore
└── README.md
```

## Hardware

- ESP32-WROOM-32 / ESP32 Dev Module
- INMP441 I2S microphone
- MAX98357A I2S amplifier and compatible speaker
- L298N dual H-bridge motor driver
- Two DC gear motors and robot chassis
- Push button
- Battery and regulated supplies suitable for the specific motors and modules

See [`docs/HARDWARE_AND_WIRING.md`](docs/HARDWARE_AND_WIRING.md) for the pin map and wiring precautions.

## Software requirements

- Windows 10/11 or another OS that supports Python and the ESP32 Arduino toolchain
- Python 3.10 or later recommended
- Arduino IDE with ESP32 board support installed
- Internet access for Groq API and gTTS
- A Groq API key

## 1. Set up the Python backend (Windows)

Open PowerShell in the repository's `server` directory:

```powershell
py -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install --upgrade pip
pip install -r requirements.txt
```

If PowerShell prevents virtual-environment activation, run the environment's Python directly:

```powershell
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
```

Set your Groq key in the same PowerShell window. Replace the example value with your own key:

```powershell
$env:GROQ_API_KEY="YOUR_GROQ_API_KEY"
```

Start the backend from the `server` directory:

```powershell
python server_robot.py
```

The server listens on port `5000`. On the PC, open `http://127.0.0.1:5000/health`; a healthy server should return a small JSON status response.

The `.env.example` file is a placeholder only. The Python code reads `GROQ_API_KEY` from the environment. Do not put a real API key in `.env.example`, source code, screenshots, or Git commits.

## 2. Configure the ESP32

1. Open `firmware/esp32_ai_robot/esp32_ai_robot.ino` in Arduino IDE.
2. Select the board matching your hardware (the project was developed with an ESP32 Dev Module / ESP32-WROOM-32).
3. Enter your Wi-Fi name and password in the marked configuration section of the sketch.
4. Find the computer's IPv4 address using `ipconfig` in Command Prompt while connected to the same Wi-Fi network.
5. Replace the example address `192.168.1.100` in **both** `askUrl` and `answerUrl` with that computer's IPv4 address. Do not use `127.0.0.1` in the ESP32 sketch.
6. Upload the sketch and open Serial Monitor to confirm Wi-Fi connection.
7. If Windows Firewall asks, allow Python on your private network.

The server exposes:

- `POST /ask` — receives the recorded WAV and returns JSON with `commands` and `response`.
- `GET /answer.wav` — serves the generated speech audio.
- `GET /health` — backend health check.

## 3. Run the robot

1. Start the Python server on the computer.
2. Power the robot using a suitable battery and regulated supplies.
3. Wait for the ESP32 to connect to Wi-Fi and print its ready message.
4. Press the push-to-talk button to record the request.
5. The server transcribes and interprets the request. The ESP32 plays the generated speech and executes any returned movement commands.

Example requests include “Move forward for two seconds”, “Turn left”, “Turn right”, and “Stop”.

## Configuration and known limitations

- **Network:** Update the Wi-Fi credentials and both ESP32 server URLs for your network. The PC's IP address can change when reconnecting to Wi-Fi.
- **Speech language:** The current backend transcription request selects English (`language="en"`).
- **Internet:** Groq and gTTS require internet access. This is not a fully offline voice assistant.
- **Audio:** The firmware is designed around a 16 kHz, 16-bit mono WAV recording flow. Recording duration and memory usage are constrained by ESP32 RAM.
- **Motor calibration:** The archived firmware currently defines `TURN_90_MS` as 500 ms. This is a timing-based turn, not encoder-based angle control. Calibrate it on the actual floor and chassis; the earlier test indicated that 500 ms overshot the desired 90-degree turn, so reduce it and test in small increments. Keep the robot clear of obstacles during calibration.
- **Motor speed:** The current firmware drives L298N enable pins HIGH rather than using closed-loop speed control/PWM. Battery voltage, motor characteristics, floor friction and chassis load affect movement.
- **Power:** Do not power motors from the ESP32 3.3 V pin. Confirm the motor, battery, BMS, regulator and module voltage/current ratings before connecting power. Use a common ground where required.
- **No motor encoders:** The current design does not measure wheel rotation, so distance and angle are approximate.

## Troubleshooting

- **ESP32 cannot reach `/ask`:** Confirm PC and ESP32 are on the same Wi-Fi, re-check the PC IPv4 address in both URLs, and check Windows Firewall.
- **Groq key missing:** Set `GROQ_API_KEY` in the PowerShell window before starting the server.
- **No transcription / poor transcription:** Check the saved `received_question.wav` on the PC and verify that it contains clear speech before changing the speech-recognition settings.
- **No speaker output:** Check MAX98357A power, speaker wiring, common ground and I2S pin assignments.
- **Motors turn too far:** Reduce `TURN_90_MS` gradually and repeat tests on the same surface.

## Safety and security

- Never commit API keys, Wi-Fi passwords, access tokens, private certificates, or personal credentials.
- If a real key was ever committed or shared publicly, revoke it with the provider and create a new one. Deleting it from the latest file alone does not remove it from Git history.
- Test motor direction with the wheels lifted before placing the robot on the floor.
- Disconnect battery power before changing wiring.

## Credits and project context

This repository documents an original student-built integration of ESP32 audio capture, a Python/Groq voice backend, speech playback and basic motor control. It is organized using common open-source repository conventions: a root README, separated firmware/backend folders, dependency list, hardware documentation and `.gitignore`.

## License

No license has been selected for this project. If you want others to reuse, modify or distribute the code, choose and add a license before publishing. Without a license, normal copyright restrictions apply.
