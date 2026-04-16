#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
ESP32 Build and Flash Script
ESP-IDF ortamını ayarlayıp projeyi derler ve ESP32'ye flash eder.
"""

import os
import sys
import subprocess
import argparse
from pathlib import Path

# ESP-IDF yolları
IDF_PATH = Path("C:/esp/v5.5.1/esp-idf")
IDF_TOOLS_PATH = Path("C:/esp/.espressif")
IDF_PYTHON_ENV = Path("C:/esp/.espressif/python_env/idf5.5_py3.11_env/Scripts/python.exe")
IDF_PY = IDF_PATH / "tools" / "idf.py"

# ESP-IDF araçları PATH'e eklenecek
TOOLS_PATHS = [
    Path("C:/esp/.espressif/tools/xtensa-esp-elf/esp-14.2.0_20241119/xtensa-esp-elf/bin"),
    Path("C:/esp/.espressif/tools/cmake/3.24.0/bin"),
    Path("C:/esp/.espressif/tools/ninja/1.12.1"),
]

# Proje dizini (bir üst dizin)
PROJECT_DIR = Path(__file__).parent.parent
BUILD_DIR = PROJECT_DIR / "build"
FLASH_ARGS_FILE = BUILD_DIR / "flash_args"

# Varsayılan flash parametreleri
DEFAULT_PORT = "COM3"
DEFAULT_BAUD = 921600


def setup_environment():
    """ESP-IDF ortam değişkenlerini ayarlar"""
    # IDF_PATH ayarla
    os.environ["IDF_PATH"] = str(IDF_PATH)
    
    # IDF_TOOLS_PATH ayarla
    os.environ["IDF_TOOLS_PATH"] = str(IDF_TOOLS_PATH)
    
    # PATH'e ESP-IDF araçlarını ekle
    current_path = os.environ.get("PATH", "")
    tools_paths = [str(p) for p in TOOLS_PATHS if p.exists()]
    new_path = os.pathsep.join(tools_paths + [current_path])
    os.environ["PATH"] = new_path
    
    print(f"IDF_PATH: {os.environ['IDF_PATH']}")
    print(f"IDF_TOOLS_PATH: {os.environ['IDF_TOOLS_PATH']}")
    print(f"PATH güncellendi: {len(tools_paths)} araç dizini eklendi")
    print("-" * 50)


def build_project():
    """Projeyi derler"""
    if not IDF_PYTHON_ENV.exists():
        print(f"Hata: ESP-IDF Python environment bulunamadı: {IDF_PYTHON_ENV}")
        sys.exit(1)
    
    if not IDF_PY.exists():
        print(f"Hata: idf.py bulunamadı: {IDF_PY}")
        sys.exit(1)
    
    print(f"Proje dizini: {PROJECT_DIR}")
    print(f"Python: {IDF_PYTHON_ENV}")
    print(f"idf.py: {IDF_PY}")
    print("-" * 50)
    print("Derleme başlıyor...")
    print("-" * 50)
    
    # idf.py build komutunu çalıştır
    cmd = [
        str(IDF_PYTHON_ENV),
        str(IDF_PY),
        "-C",
        str(PROJECT_DIR),
        "build"
    ]
    
    try:
        result = subprocess.run(cmd, cwd=str(PROJECT_DIR))
        
        if result.returncode == 0:
            print("-" * 50)
            print("[OK] Derleme başarıyla tamamlandı!")
        else:
            print("-" * 50)
            print(f"[HATA] Derleme başarısız! Çıkış kodu: {result.returncode}")
            sys.exit(1)
            
    except KeyboardInterrupt:
        print("\n\nDerleme kullanıcı tarafından iptal edildi.")
        sys.exit(1)
    except Exception as e:
        print(f"\nHata: {e}")
        import traceback
        traceback.print_exc()
        sys.exit(1)


def find_esptool_py():
    """ESP-IDF'nin esptool.py'sini bulur"""
    idf_path = os.environ.get('IDF_PATH', str(IDF_PATH))
    esptool_path = Path(idf_path) / "components" / "esptool_py" / "esptool" / "esptool.py"
    
    if esptool_path.exists():
        return str(esptool_path)
    
    print("Hata: esptool.py bulunamadı!")
    print(f"Aranan konum: {esptool_path}")
    sys.exit(1)


def parse_flash_args():
    """flash_args dosyasını okuyup flash komutunu oluşturur"""
    if not FLASH_ARGS_FILE.exists():
        print(f"Hata: flash_args dosyası bulunamadı: {FLASH_ARGS_FILE}")
        print("Lütfen önce projeyi derleyin: idf.py build")
        sys.exit(1)
    
    flash_args = []
    with open(FLASH_ARGS_FILE, 'r') as f:
        for line in f:
            line = line.strip()
            if line:
                flash_args.extend(line.split())
    
    return flash_args


def flash_esp32(port=DEFAULT_PORT, baud=DEFAULT_BAUD, erase_flash=False):
    """ESP32'ye firmware flash eder"""
    
    print(f"\n{'=' * 50}")
    print("FLASH İŞLEMİ")
    print(f"{'=' * 50}")
    print(f"Proje dizini: {PROJECT_DIR}")
    print(f"Build dizini: {BUILD_DIR}")
    print(f"Port: {port}")
    print(f"Baud rate: {baud}")
    print("-" * 50)
    
    # Build dizinini kontrol et
    if not BUILD_DIR.exists():
        print(f"Hata: Build klasörü bulunamadı: {BUILD_DIR}")
        print("\nLütfen önce projeyi derleyin:")
        print("  idf.py build")
        sys.exit(1)
    
    # flash_args dosyasını oku
    flash_args = parse_flash_args()
    
    # Python ve esptool.py'yi bul
    python_exe = str(IDF_PYTHON_ENV)
    esptool_path = find_esptool_py()
    
    print(f"Python: {python_exe}")
    print(f"esptool.py: {esptool_path}")
    print("-" * 50)
    
    # Flash komutunu oluştur
    cmd = [python_exe, esptool_path, "--chip", "esp32s3", "--port", port, "--baud", str(baud)]
    
    if erase_flash:
        cmd.append("erase_flash")
        print("Flash siliniyor...")
        print(f"Komut: {' '.join(cmd)}")
        print("-" * 50)
        
        try:
            result = subprocess.run(cmd, cwd=str(BUILD_DIR))
            
            if result.returncode != 0:
                print("Hata: Flash silme işlemi başarısız!")
                sys.exit(1)
            print("Flash başarıyla silindi.")
            print("-" * 50)
        except Exception as e:
            print(f"Hata: {e}")
            sys.exit(1)
    
    # Flash komutunu tamamla
    cmd.append("write_flash")
    cmd.extend(flash_args)
    
    print("Flash işlemi başlıyor...")
    print(f"Komut: {' '.join(cmd)}")
    print("-" * 50)
    
    # Flash işlemini çalıştır
    try:
        result = subprocess.run(cmd, cwd=str(BUILD_DIR))
        
        if result.returncode == 0:
            print("-" * 50)
            print("[OK] Flash işlemi başarıyla tamamlandı!")
            print(f"ESP32'yi {port} portu üzerinden programladınız.")
        else:
            print("-" * 50)
            print("[HATA] Flash işlemi başarısız!")
            print(f"Çıkış kodu: {result.returncode}")
            sys.exit(1)
            
    except KeyboardInterrupt:
        print("\n\nFlash işlemi kullanıcı tarafından iptal edildi.")
        sys.exit(1)
    except Exception as e:
        print(f"\nHata: {e}")
        import traceback
        traceback.print_exc()
        sys.exit(1)


def main():
    """Ana fonksiyon"""
    parser = argparse.ArgumentParser(
        description="ESP32 projesini derler ve ESP32'ye flash eder",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Örnek kullanım:
  python build_flash.py                    # Derle ve COM3 portuna flash et
  python build_flash.py --no-flash         # Sadece derle, flash etme
  python build_flash.py -p COM5           # COM5 portunu kullanarak flash et
  python build_flash.py -p COM3 -b 115200  # Düşük baud rate ile flash et
  python build_flash.py --erase            # Flash'i silip yeniden flash et
        """
    )
    
    parser.add_argument(
        "--no-flash",
        action="store_true",
        help="Sadece derle, flash etme"
    )
    
    parser.add_argument(
        "-p", "--port",
        default=DEFAULT_PORT,
        help=f"Serial port (varsayılan: {DEFAULT_PORT})"
    )
    
    parser.add_argument(
        "-b", "--baud",
        type=int,
        default=DEFAULT_BAUD,
        help=f"Baud rate (varsayılan: {DEFAULT_BAUD})"
    )
    
    parser.add_argument(
        "--erase",
        action="store_true",
        help="Flash'i silip yeniden flash et"
    )
    
    args = parser.parse_args()
    
    # Ortamı ayarla
    setup_environment()
    
    # Projeyi derle
    build_project()
    
    # Flash işlemini yap (eğer --no-flash belirtilmemişse)
    if not args.no_flash:
        flash_esp32(port=args.port, baud=args.baud, erase_flash=args.erase)
    else:
        print("\n[INFO] Flash işlemi atlandı (--no-flash parametresi kullanıldı)")


if __name__ == "__main__":
    main()
