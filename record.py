import serial
import time
import wave
import struct
import os

# --- CONFIGURATION ---
SERIAL_PORT = 'COM3'  # Ensure this matches your port
BAUD_RATE = 2000000   # Matches Arduino
SAMPLE_RATE = 16000
DURATION = 3          # Seconds
NUM_CLIPS = 20        # UPDATED: Now records 20 clips
# ---------------------

def record_clip(label, index):
    # --- MANUAL PAUSE HERE ---
    print(f"\n----------------------------------------")
    print(f"Next: {label} - Clip {index+1}/{NUM_CLIPS}")
    input(f"Queue up your audio source, then press ENTER to record...")
    # -------------------------

    print(f"Starting in 3...")
    time.sleep(0.5)
    print(f"2...")
    time.sleep(0.5)
    print(f"1...")
    time.sleep(0.5)
    print(f"*** PLAY AUDIO NOW ***")
    
    try:
        # Open Serial Port
        ser = serial.Serial(SERIAL_PORT, BAUD_RATE)
        ser.flushInput()
    except Exception as e:
        print(f"Error: {e}")
        return

    target_bytes = SAMPLE_RATE * 2 * DURATION
    raw_bytes = bytearray()
    
    start_time = time.time()
    
    # Loop until we have enough data
    while len(raw_bytes) < target_bytes:
        if ser.in_waiting:
            new_data = ser.read(ser.in_waiting)
            raw_bytes.extend(new_data)
        
        # Safety timeout
        if (time.time() - start_time) > (DURATION + 2):
            print("Warning: Timeout reached.")
            break

    ser.close()
    
    print(f"Captured {len(raw_bytes)} bytes.")
    
    if not os.path.exists(label):
        os.makedirs(label)
        
    filename = f"{label}/{label}_{index}.wav"
    
    with wave.open(filename, 'w') as f:
        f.setnchannels(1)
        f.setsampwidth(2) 
        f.setframerate(SAMPLE_RATE)
        f.writeframes(raw_bytes)
            
    print(f"Saved {filename}")

def main():
    print("Arduino Binary Audio Recorder")
    label = input("Enter Language Label: ").strip()
    if not label: return

    for i in range(NUM_CLIPS):
        record_clip(label, i)
    print("Done with this batch!")

if __name__ == "__main__":
    main()
    