from flask import Flask, request, send_file, jsonify, make_response
from groq import Groq
from gtts import gTTS
import imageio_ffmpeg
import subprocess
import os
import json
import re
import shutil
import tempfile
import wave
import struct
import math
import threading

# =========================================================
# CONFIGURATION
# =========================================================
# In PowerShell, set the key before starting this server:
#   $env:GROQ_API_KEY="YOUR_NEW_GROQ_KEY"
#   python server_robot.py
# The key previously pasted in the source file should be revoked.

GROQ_API_KEY = os.getenv("GROQ_API_KEY")
if not GROQ_API_KEY:
    raise RuntimeError(
        "GROQ_API_KEY is missing. In PowerShell run: "
        '$env:GROQ_API_KEY="YOUR_NEW_GROQ_KEY"'
    )

client = Groq(api_key=GROQ_API_KEY)
app = Flask(__name__)
app.config["MAX_CONTENT_LENGTH"] = 5 * 1024 * 1024

SERVER_IP = "192.168.1.100"  # update if your PC IPv4 address changes
SERVER_PORT = 5000
SAMPLE_RATE = 16000
CHANNELS = 1
SAMPLE_WIDTH = 2  # signed 16-bit PCM

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
QUESTION_PATH = os.path.join(BASE_DIR, "received_question.wav")
ANSWER_WAV_PATH = os.path.join(BASE_DIR, "answer.wav")
FFMPEG_PATH = imageio_ffmpeg.get_ffmpeg_exe()

# Serialize requests because this project intentionally uses one shared
# received_question.wav and one shared answer.wav for one ESP32 robot.
REQUEST_LOCK = threading.Lock()

SYSTEM_PROMPT = """
You are a knowledgeable, friendly voice assistant connected to a small
wheeled robot. Respond to the question actually asked.

Robot actions: FORWARD, BACKWARD, LEFT, RIGHT, STOP.
Only issue a command if the user clearly requests movement or stopping.
For ordinary questions, commands must be an empty array and response must
answer the question usefully. Do not treat ordinary questions as movement.
LEFT and RIGHT mean a 90-degree turn and always use duration_ms null.
For FORWARD/BACKWARD, convert explicitly stated durations to milliseconds;
if no duration is stated, use duration_ms null. STOP uses duration_ms null.
Preserve action order and return no more than six commands.
If the user speaks Hindi, answer in Hindi. If Marathi, answer in Marathi.
If English, answer in English. Do not invent facts when the question is
unintelligible; ask the user to repeat it. Keep answers speakable and normally
short (one to five sentences), but answer the question adequately.
Return only JSON matching the supplied schema.
"""

# =========================================================
# AUDIO DIAGNOSTICS
# =========================================================
def inspect_wav(filepath):
    """Validate expected PCM WAV format and report signal levels."""
    try:
        with wave.open(filepath, "rb") as wav:
            channels = wav.getnchannels()
            sample_width = wav.getsampwidth()
            rate = wav.getframerate()
            frame_count = wav.getnframes()
            duration = frame_count / float(rate or 1)
            if channels != CHANNELS or sample_width != SAMPLE_WIDTH or rate != SAMPLE_RATE:
                raise ValueError(
                    f"Unexpected WAV format: channels={channels}, "
                    f"sample_width={sample_width}, sample_rate={rate}; "
                    "expected mono, 16-bit PCM, 16000 Hz."
                )
            raw = wav.readframes(frame_count)
    except (wave.Error, EOFError) as exc:
        raise ValueError(f"Invalid WAV file: {exc}") from exc

    total = 0
    squares = 0
    peak = 0
    clipped = 0
    count = 0
    # WAV PCM is little-endian. Process in blocks so no huge list is created.
    usable_bytes = len(raw) - (len(raw) % 2)
    for (sample,) in struct.iter_unpack("<h", raw[:usable_bytes]):
        absolute = abs(sample)
        peak = max(peak, absolute)
        squares += sample * sample
        total += sample
        count += 1
        if absolute >= 32760:
            clipped += 1

    rms = math.sqrt(squares / count) if count else 0.0
    mean = total / count if count else 0.0
    clip_percent = (100.0 * clipped / count) if count else 0.0
    return {
        "channels": channels,
        "sample_width": sample_width,
        "sample_rate": rate,
        "frames": frame_count,
        "duration": duration,
        "rms": rms,
        "peak": peak,
        "mean": mean,
        "clip_percent": clip_percent,
    }

# =========================================================
# SPEECH TO TEXT
# =========================================================
def transcribe_audio(filepath):
    print("Sending audio to Whisper...")
    with open(filepath, "rb") as wav_file:
        # Keep English forced for the user's currently intended English
        # interaction. If Hindi/Marathi input is desired later, remove this
        # language setting or choose it deliberately.
        result = client.audio.transcriptions.create(
            file=(os.path.basename(filepath), wav_file.read()),
            model="whisper-large-v3",
            language="en",
            temperature=0.0,
            prompt=(
                "English speech with an Indian accent, in a conversation with "
                "an AI assistant robot. Relevant terms: ESP32, INMP441, "
                "MAX98357A, L298N, forward, backward, turn left, turn right, "
                "stop, motor, speaker, microphone, battery, Wi-Fi."
            ),
            response_format="verbose_json",
        )

    text = (getattr(result, "text", "") or "").strip()
    detected = getattr(result, "language", None)
    print("Whisper-reported language:", detected or "not provided")
    segments = getattr(result, "segments", None) or []
    if segments:
        for idx, segment in enumerate(segments, 1):
            seg_text = getattr(segment, "text", "")
            no_speech = getattr(segment, "no_speech_prob", None)
            logprob = getattr(segment, "avg_logprob", None)
            print(
                f"Whisper segment {idx}: {seg_text!r}; "
                f"no_speech_prob={no_speech}; avg_logprob={logprob}"
            )
    print("Recognized speech:", text if text else "<EMPTY>")
    return text

# =========================================================
# AI PROCESSING
# =========================================================
def ask_ai(question):
    response = client.chat.completions.create(
        model="openai/gpt-oss-20b",
        messages=[
            {"role": "system", "content": SYSTEM_PROMPT},
            {"role": "user", "content": question},
        ],
        temperature=0,
        response_format={
            "type": "json_schema",
            "json_schema": {
                "name": "robot_command_sequence",
                "strict": True,
                "schema": {
                    "type": "object",
                    "properties": {
                        "commands": {
                            "type": "array",
                            "items": {
                                "type": "object",
                                "properties": {
                                    "action": {
                                        "type": "string",
                                        "enum": ["FORWARD", "BACKWARD", "LEFT", "RIGHT", "STOP"],
                                    },
                                    "duration_ms": {"type": ["integer", "null"]},
                                },
                                "required": ["action", "duration_ms"],
                                "additionalProperties": False,
                            },
                            "maxItems": 6,
                        },
                        "response": {"type": "string"},
                    },
                    "required": ["commands", "response"],
                    "additionalProperties": False,
                },
            },
        },
    )
    content = response.choices[0].message.content
    if not content:
        raise RuntimeError("Groq returned an empty response.")
    parsed = json.loads(content)
    # Never allow unexpected movement actions through, even if the model errs.
    allowed = {"FORWARD", "BACKWARD", "LEFT", "RIGHT", "STOP"}
    safe_commands = []
    for item in parsed.get("commands", [])[:6]:
        action = str(item.get("action", "")).upper()
        if action not in allowed:
            continue
        duration = item.get("duration_ms")
        if action in {"LEFT", "RIGHT", "STOP"}:
            duration = None
        elif duration is not None:
            try:
                duration = max(0, min(int(duration), 10000))
            except (TypeError, ValueError):
                duration = None
        safe_commands.append({"action": action, "duration_ms": duration})
    return {"commands": safe_commands, "response": str(parsed.get("response", "")).strip()}

# =========================================================
# TTS CLEANING AND SENTENCE SPLITTING
# =========================================================
def detect_language(text):
    if not text:
        return "en"
    devanagari = len(re.findall(r"[\u0900-\u097F]", text))
    latin = len(re.findall(r"[A-Za-z]", text))
    arabic = len(re.findall(r"[\u0600-\u06FF]", text))
    cyrillic = len(re.findall(r"[\u0400-\u04FF]", text))
    if devanagari > latin and devanagari >= arabic and devanagari >= cyrillic:
        marathi_words = ["आहे", "आहेत", "मध्ये", "म्हणजे", "करतो", "करते", "तुम्ही", "काय", "कसे", "कशी", "कुठे", "महाराष्ट्र", "पुणे", "कोल्हापूर"]
        return "mr" if any(word in text for word in marathi_words) else "hi"
    if arabic > latin and arabic > cyrillic:
        return "ar"
    if cyrillic > latin:
        return "ru"
    return "en"

EMOJI_RE = re.compile(
    "["
    "\\U0001F000-\\U0001FAFF"
    "\\U00002600-\\U000027BF"
    "\\U0001F1E6-\\U0001F1FF"
    "]+",
    flags=re.UNICODE,
)

def clean_text_for_tts(text):
    """Remove markdown/list decoration that should not be spoken literally."""
    text = text or ""
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    # Remove markdown code fences and simple heading/bold/inline markers.
    text = re.sub(r"```.*?```", " ", text, flags=re.DOTALL)
    text = re.sub(r"(?m)^\s{0,3}#{1,6}\s*", "", text)
    text = re.sub(r"(?m)^\s*(?:[-*•]|\d+[.)])\s+", "", text)
    text = text.replace("**", "").replace("__", "").replace("`", "")
    # Remove emoji pictographs so TTS receives words and punctuation only.
    text = EMOJI_RE.sub(" ", text)
    text = re.sub(r"[ \t]+", " ", text)
    lines = [line.strip() for line in text.split("\n") if line.strip()]
    return ". ".join(lines).strip()


def split_into_sentences(text, max_chars=180):
    text = clean_text_for_tts(text)
    if not text:
        return []
    raw_sentences = re.split(r"(?<=[.!?।])\s+", text)
    chunks = []
    for sentence in raw_sentences:
        sentence = sentence.strip()
        if not sentence:
            continue
        words = sentence.split()
        current = ""
        for word in words:
            candidate = word if not current else current + " " + word
            if len(candidate) <= max_chars:
                current = candidate
            else:
                if current:
                    chunks.append(current)
                while len(word) > max_chars:
                    chunks.append(word[:max_chars])
                    word = word[max_chars:]
                current = word
        if current:
            chunks.append(current)
    return chunks


# =========================================================
# WAV / TTS CREATION
# =========================================================
def run_ffmpeg(args):
    result = subprocess.run(
        [FFMPEG_PATH, "-hide_banner", "-loglevel", "error", *args],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError("FFmpeg failed: " + (result.stderr.strip() or f"exit {result.returncode}"))


def generate_tts_chunk(text, index, language, workdir):
    mp3_path = os.path.join(workdir, f"chunk_{index:03d}.mp3")
    wav_path = os.path.join(workdir, f"chunk_{index:03d}.wav")
    print(f"TTS chunk {index}: {text}")
    gTTS(text=text, lang=language, tld="co.in", slow=False).save(mp3_path)
    run_ffmpeg([
        "-y", "-i", mp3_path,
        "-ar", str(SAMPLE_RATE), "-ac", str(CHANNELS),
        "-c:a", "pcm_s16le", wav_path,
    ])
    if not os.path.isfile(wav_path) or os.path.getsize(wav_path) <= 44:
        raise RuntimeError(f"TTS chunk {index} produced an empty/invalid WAV.")
    return wav_path


def generate_speech(text):
    clean_text = clean_text_for_tts(text)
    if not clean_text:
        clean_text = "Sorry, I could not generate a response."
    language = detect_language(clean_text)
    chunks = split_into_sentences(clean_text)
    if not chunks:
        chunks = [clean_text[:180]]
    print(f"TTS language: {language}; chunks: {len(chunks)}")

    workdir = tempfile.mkdtemp(prefix="robot_tts_", dir=BASE_DIR)
    pending_wav = os.path.join(BASE_DIR, "answer_pending.wav")
    try:
        wav_files = [
            generate_tts_chunk(chunk, i, language, workdir)
            for i, chunk in enumerate(chunks, start=1)
        ]
        concat_path = os.path.join(workdir, "concat.txt")
        with open(concat_path, "w", encoding="utf-8", newline="\n") as out:
            out.write("ffconcat version 1.0\n")
            for path in wav_files:
                # Use forward slashes for FFmpeg on Windows.
                ffmpeg_path = os.path.abspath(path).replace("\\", "/")
                out.write(f"file '{ffmpeg_path}'\n")
        run_ffmpeg([
            "-y", "-f", "concat", "-safe", "0", "-i", concat_path,
            "-ar", str(SAMPLE_RATE), "-ac", str(CHANNELS),
            "-c:a", "pcm_s16le", pending_wav,
        ])
        with wave.open(pending_wav, "rb") as wav:
            if (wav.getframerate() != SAMPLE_RATE or
                    wav.getnchannels() != CHANNELS or
                    wav.getsampwidth() != SAMPLE_WIDTH):
                raise RuntimeError("Final WAV has an unexpected audio format.")
            duration = wav.getnframes() / float(wav.getframerate())
        if os.path.getsize(pending_wav) <= 44:
            raise RuntimeError("Final WAV is empty.")
        os.replace(pending_wav, ANSWER_WAV_PATH)
        print(f"Final answer.wav: {os.path.getsize(ANSWER_WAV_PATH)} bytes, {duration:.1f} seconds")
    finally:
        shutil.rmtree(workdir, ignore_errors=True)
        if os.path.exists(pending_wav):
            try:
                os.remove(pending_wav)
            except OSError:
                pass


# =========================================================
# ROUTES
# =========================================================
@app.route("/ask", methods=["POST"])
def ask():
    # One robot uses the shared /answer.wav endpoint; serialize requests.
    with REQUEST_LOCK:
        print("\n" + "=" * 42)
        print("/ASK REQUEST RECEIVED")
        print("=" * 42)
        try:
            if "audio" in request.files:
                request.files["audio"].save(QUESTION_PATH)
            else:
                with open(QUESTION_PATH, "wb") as out:
                    out.write(request.get_data(cache=False))

            size = os.path.getsize(QUESTION_PATH)
            print(f"Audio received: {size} bytes")
            if size < 100:
                raise ValueError("Uploaded audio is too small to contain a useful recording.")

            metrics = inspect_wav(QUESTION_PATH)
            print(
                "WAV diagnostics: "
                f"duration={metrics['duration']:.2f}s, "
                f"rate={metrics['sample_rate']}Hz, channels={metrics['channels']}, "
                f"RMS={metrics['rms']:.1f}, peak={metrics['peak']}, "
                f"clipped={metrics['clip_percent']:.3f}%"
            )
            # Silence can make a speech model hallucinate phrases. The threshold
            # is intentionally very low; otherwise we still run Whisper and log levels.
            if metrics["rms"] < 8 and metrics["peak"] < 50:
                question = ""
                print("Audio is nearly silent; skipping Whisper to avoid a hallucinated transcript.")
            else:
                question = transcribe_audio(QUESTION_PATH)

            if not question:
                answer = "I could not hear you clearly. Please speak closer to the microphone and try again."
                result = {"commands": [], "response": answer}
            else:
                result = ask_ai(question)
                answer = (result.get("response", "") or "").strip()
                if not answer:
                    answer = "Sorry, I could not prepare an answer. Please try again."
                result["response"] = answer

            print("Recognized speech:", question or "<NO CLEAR SPEECH>")
            print("Commands:", result.get("commands", []))
            print("Answer:", answer)

            # Remove stale WAV before synthesis so a failed TTS request cannot
            # accidentally lead the ESP32 to play a previous answer.
            try:
                if os.path.exists(ANSWER_WAV_PATH):
                    os.remove(ANSWER_WAV_PATH)
            except OSError:
                pass
            generate_speech(answer)

            payload = {
                "commands": result.get("commands", []),
                "response": answer,
            }
            print("Answer ready at /answer.wav")
            return jsonify(payload), 200

        except Exception as exc:
            print("SERVER ERROR:", type(exc).__name__, str(exc))
            return jsonify({
                "commands": [],
                "response": "Sorry, there was a server problem. Please try again.",
            }), 500


@app.route("/answer.wav", methods=["GET"])
def get_answer():
    if not os.path.isfile(ANSWER_WAV_PATH):
        return "answer.wav not available", 404
    response = make_response(send_file(
        ANSWER_WAV_PATH,
        mimetype="audio/wav",
        as_attachment=False,
        conditional=False,
        etag=False,
        max_age=0,
    ))
    response.headers["Cache-Control"] = "no-store, no-cache, must-revalidate, max-age=0"
    response.headers["Pragma"] = "no-cache"
    return response


@app.get("/health")
def health():
    return jsonify({"status": "ok", "tts_wav_ready": os.path.isfile(ANSWER_WAV_PATH)})


if __name__ == "__main__":
    print("=" * 42)
    print("AI ROBOT SERVER STARTED")
    print(f"Server URL: http://{SERVER_IP}:{SERVER_PORT}")
    print("Ask endpoint: POST /ask")
    print("Audio endpoint: GET /answer.wav")
    print("STT: whisper-large-v3 (English selected)")
    print("LLM: openai/gpt-oss-20b")
    print("TTS: gTTS sentence chunks + FFmpeg PCM WAV merge")
    print("=" * 42)
    app.run(host="0.0.0.0", port=SERVER_PORT, threaded=False)
