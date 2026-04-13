import serial
import time
import socket
import re

UDP_PORT = 8266
BAUD = 115200

def discover_device():
    print(f"Scanning for device on UDP port {UDP_PORT}...")
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.settimeout(5)
    
    try:
        # Broadcast DISCOVER message
        sock.sendto(b"DISCOVER", ("255.255.255.255", UDP_PORT))
        
        while True:
            data, addr = sock.recvfrom(1024)
            msg = data.decode('utf-8', errors='ignore')
            if "fishfeeder" in msg:
                ip = msg.split(":")[-1]
                print(f"Found device: {msg} at {addr[0]}")
                return ip
    except socket.timeout:
        print("Discovery timed out. No device found.")
    finally:
        sock.close()
    return None

def run_debug(port):
    try:
        print(f"Connecting to Serial {port}...")
        ser = serial.Serial(port, BAUD, timeout=2)
        time.sleep(3)  # Wait for reset
        ser.reset_input_buffer()
        
        print("--- Feeder Debug Script ---")
        
        # 1. Get current status
        print("Requesting status (L)...")
        ser.write(b'L\n')
        time.sleep(2)
        
        raw_output = ser.read_all().decode('utf-8', errors='ignore')
        print("Raw Output:")
        print(raw_output)
        
        # 2. Parse current time from device
        time_match = re.search(r"Time:\s+(\d+):(\d+):(\d+)", raw_output)
        
        if not time_match:
            print("Error: Could not parse time from device output.")
            return

        current_hour = int(time_match.group(1))
        current_min = int(time_match.group(2))
        print(f"Device Time: {current_hour:02}:{current_min:02}")

        # 3. Calculate target time (1 minute from now)
        target_min = current_min + 1
        target_hour = current_hour
        if target_min >= 60:
            target_min = 0
            target_hour = (target_hour + 1) % 24
            
        print(f"Setting Slot 0 to {target_hour:02}:{target_min:02} for testing...")
        
        # 4. Send Set command: S <slot> <h> <m>
        cmd = f"S 0 {target_hour} {target_min}\n".encode()
        ser.write(cmd)
        time.sleep(1)
        print(ser.read_all().decode('utf-8', errors='ignore'))
        
        # 5. Monitor for the next 3 minutes
        print(f"Monitoring for trigger at {target_hour:02}:{target_min:02} (3 mins)...")
        start_time = time.time()
        while time.time() - start_time < 180:
            if ser.in_waiting:
                line = ser.readline().decode('utf-8', errors='ignore').strip()
                if line:
                    print(f" LOG: {line}")
                    if "[SCHED] Slot 0 triggered" in line:
                        print(">>> SUCCESS: FEEDING TRIGGERED!")
            time.sleep(0.1)
            
    except Exception as e:
        print(f"Error: {e}")
    finally:
        if 'ser' in locals():
            ser.close()

if __name__ == "__main__":
    # First try discovery
    device_ip = discover_device()
    if device_ip:
        print(f"Device IP discovered: {device_ip}")
        print(f"You can now access the web UI at http://{device_ip}/")
    
    # Run serial debug (assuming local connection)
    run_debug('/dev/ttyUSB0')
