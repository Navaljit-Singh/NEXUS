import os
import time
import requests

# --- CONFIGURATION ---
BOT_TOKEN = "8946088451:AAGXMn70oEQ63MSt4DMddzmFaVVkePNhbUE"
CHAT_ID = "5585837535"
FILE_PATH = r"D:\NEXUS\dec21.txt"    # Update with your exact file path
INTERVAL_SECONDS = 600  # 10 minutes
# ---------------------

def send_message_to_telegram(text):
    base_url = "https://" + "api." + "telegram.org" + "/bot"
    url = f"{base_url}{BOT_TOKEN}/sendMessage"
    try:
        # Telegram messages have a 4096-character limit; send the last 4000 chars if huge
        if len(text) > 4000:
            text = "...(truncated)\n" + text[-4000:]

        response = requests.post(
            url,
            data={
                "chat_id": CHAT_ID,
                "text": f"📊 **P&L Update ({time.strftime('%H:%M:%S')})**\n```\n{text}\n```",
                "parse_mode": "Markdown"
            },
            timeout=15
        )
        if response.status_code == 200:
            print(f"[{time.strftime('%H:%M:%S')}] Sent latest logs to Telegram.")
            return True
        else:
            print(f"[{time.strftime('%H:%M:%S')}] Failed to send: {response.text}")
            return False
    except Exception as e:
        print(f"[{time.strftime('%H:%M:%S')}] Error sending message: {e}")
        return False

if __name__ == "__main__":
    print(f"Tracking {FILE_PATH} | Sending new logs every {INTERVAL_SECONDS // 60} minutes...")
    last_position = 0

    # If the file already exists when starting, jump to the end so you only get NEW logs
    if os.path.exists(FILE_PATH):
        last_position = os.path.getsize(FILE_PATH)

    try:
        while True:
            time.sleep(INTERVAL_SECONDS)

            if not os.path.exists(FILE_PATH):
                print(f"[{time.strftime('%H:%M:%S')}] Waiting for {FILE_PATH} to be created...")
                continue

            current_size = os.path.getsize(FILE_PATH)

            # Handle case where log file was cleared/recreated for a new session
            if current_size < last_position:
                last_position = 0

            if current_size > last_position:
                with open(FILE_PATH, "r", encoding="utf-8", errors="replace") as f:
                    f.seek(last_position)
                    new_logs = f.read().strip()

                if new_logs:
                    if send_message_to_telegram(new_logs):
                        last_position = current_size
            else:
                print(f"[{time.strftime('%H:%M:%S')}] No new logs in the last 10 minutes.")

    except KeyboardInterrupt:
        print("\nStopped P&L log reporter.")
