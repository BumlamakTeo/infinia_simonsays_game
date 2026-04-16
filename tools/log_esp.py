#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
ESP32 Log Kaydetme Script
USB uzerinden UART ile ESP32'den gelen loglari kaydeder.
"""

import sys
import time
import argparse
from pathlib import Path
from datetime import datetime

# Proje kok dizini
PROJECT_ROOT = Path(__file__).parent.parent
LOGS_DIR = PROJECT_ROOT / "tools" / "logs"

# Varsayilan ayarlar
DEFAULT_PORT = "COM3"
DEFAULT_BAUD = 115200
DEFAULT_DURATION = 20  # saniye

def ensure_logs_directory():
    """Logs klasorunu olusturur"""
    LOGS_DIR.mkdir(parents=True, exist_ok=True)
    return LOGS_DIR


def get_log_filename():
    """Timestamp ile log dosya adi olusturur"""
    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    return f"esp32_log_{timestamp}.txt"


def log_serial_port(port, baud, duration):
    """Serial port uzerinden loglari okur ve dosyaya yazar"""
    logs_dir = ensure_logs_directory()
    log_filename = get_log_filename()
    log_filepath = logs_dir / log_filename
    
    print(f"Port: {port}")
    print(f"Baud rate: {baud}")
    print(f"Sure: {duration} saniye")
    print(f"Log dosyasi: {log_filepath}")
    print("-" * 50)
    
    try:
        # Serial port'u ac
        ser = serial.Serial(port, baud, timeout=1)
        print(f"[OK] {port} portuna baglandi")
        print(f"[INFO] {duration} saniye boyunca loglar kaydediliyor...")
        print("-" * 50)
        
        start_time = time.time()
        line_count = 0
        last_status_time = 0  # Son status mesaji zamanini takip et
        
        with open(log_filepath, 'w', encoding='utf-8') as log_file:
            # Dosya basligi yaz
            log_file.write(f"ESP32 Log Kaydi\n")
            log_file.write(f"Baslangic: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}\n")
            log_file.write(f"Port: {port}\n")
            log_file.write(f"Baud Rate: {baud}\n")
            log_file.write(f"Sure: {duration} saniye\n")
            log_file.write("-" * 50 + "\n\n")
            
            while True:
                elapsed_time = time.time() - start_time
                
                if elapsed_time >= duration:
                    break
                
                # Serial port'tan veri oku
                if ser.in_waiting > 0:
                    try:
                        line = ser.readline()
                        if line:
                            # Decode et ve dosyaya yaz
                            decoded_line = line.decode('utf-8', errors='replace').rstrip()
                            if decoded_line:
                                timestamp = datetime.now().strftime('%H:%M:%S')
                                log_line = f"[{timestamp}] {decoded_line}\n"
                                log_file.write(log_line)
                                log_file.flush()  # Aninda diske yaz
                                
                                # Ekrana da yazdir
                                print(decoded_line, end='\n', flush=True)
                                line_count += 1
                    except UnicodeDecodeError:
                        # Hatali karakterleri atla
                        continue
                    except Exception as e:
                        print(f"\n[UYARI] Okuma hatasi: {e}")
                        continue
                else:
                    # Veri yoksa kisa bir bekleme yap
                    time.sleep(0.1)
                
                # Kalan sureyi goster (her 5 saniyede bir sadece bir kere)
                current_elapsed_int = int(elapsed_time)
                if current_elapsed_int % 5 == 0 and current_elapsed_int > 0 and current_elapsed_int != last_status_time:
                    remaining = duration - elapsed_time
                    if remaining > 0:
                        print(f"[INFO] Kalan sure: {remaining:.1f} saniye", end='\r', flush=True)
                        last_status_time = current_elapsed_int  # Son yazdirma zamanini kaydet
        
        # Serial port'u kapat
        ser.close()
        
        print("\n" + "-" * 50)
        print(f"[OK] Log kaydi tamamlandi!")
        print(f"Toplam satir sayisi: {line_count}")
        print(f"Log dosyasi: {log_filepath}")
        print(f"Dosya boyutu: {log_filepath.stat().st_size} bytes")
        
    except serial.SerialException as e:
        print(f"\n[HATA] Serial port hatasi: {e}")
        print(f"Port '{port}' acilamiyor veya mevcut degil.")
        print("\nKontrol edin:")
        print("  - ESP32 bagli mi?")
        print("  - Port numarasi dogru mu?")
        print("  - Port baska bir program tarafindan kullaniliyor mu?")
        sys.exit(1)
    except KeyboardInterrupt:
        print("\n\n[UYARI] Log kaydi kullanici tarafindan iptal edildi.")
        if 'ser' in locals():
            ser.close()
        if log_filepath.exists():
            print(f"Kismi log dosyasi kaydedildi: {log_filepath}")
        sys.exit(0)
    except Exception as e:
        print(f"\n[HATA] Beklenmeyen hata: {e}")
        import traceback
        traceback.print_exc()
        if 'ser' in locals():
            ser.close()
        sys.exit(1)


def main():
    parser = argparse.ArgumentParser(
        description="ESP32'den UART uzerinden loglari kaydeder",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Ornek kullanim:
  python log_esp.py                    # 20 saniye boyunca COM3'ten log kaydet
  python log_esp.py -p COM5           # COM5 portundan log kaydet
  python log_esp.py -d 60             # 60 saniye boyunca log kaydet
  python log_esp.py -p COM3 -d 30 -b 921600  # Ozel ayarlarla log kaydet
        """
    )
    
    parser.add_argument(
        "-p", "--port",
        default=DEFAULT_PORT,
        help=f"Serial port (varsayilan: {DEFAULT_PORT})"
    )
    
    parser.add_argument(
        "-b", "--baud",
        type=int,
        default=DEFAULT_BAUD,
        help=f"Baud rate (varsayilan: {DEFAULT_BAUD})"
    )
    
    parser.add_argument(
        "-d", "--duration",
        type=int,
        default=DEFAULT_DURATION,
        help=f"Kayit suresi (saniye) (varsayilan: {DEFAULT_DURATION})"
    )
    
    args = parser.parse_args()
    
    if args.duration <= 0:
        print("Hata: Sure pozitif bir sayi olmalidir!")
        sys.exit(1)
    
    log_serial_port(port=args.port, baud=args.baud, duration=args.duration)


if __name__ == "__main__":
    # pyserial kontrolü
    try:
        import serial
    except ImportError:
        print("Hata: pyserial modulu bulunamadi!")
        print("Lutfen yukleyin: pip install pyserial")
        sys.exit(1)
    
    main()
