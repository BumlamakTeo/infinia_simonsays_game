import serial
import serial.tools.list_ports
import time

# --- PROTOKOL TEMELİ (Orijinal yapı korundu) ---
def checksum(cihaz_id, len_byte, cmd, data):
    cs = cihaz_id ^ len_byte ^ cmd
    for b in data:
        cs ^= b
    return cs

def paket_olustur(cihaz_id, cmd, data):
    len_byte = 1 + len(data)
    cs = checksum(cihaz_id, len_byte, cmd, data)
    return bytes([0xAA, cihaz_id, len_byte, cmd] + data + [cs, 0x55])

# --- KOMUT FONKSİYONLARI ---
def send_text(ser, cid, panel, metin):
    data = [panel] + [ord(c) for c in metin]
    ser.write(paket_olustur(cid, 0x02, data))
    print(f">> [Cihaz {cid}] Panel {panel} Metin: {metin}")

def send_color(ser, cid, panel, renk_idx):
    ser.write(paket_olustur(cid, 0x03, [panel, renk_idx]))
    print(f">> [Cihaz {cid}] Panel {panel} Renk Indeksi: {renk_idx}")

def send_score(ser, cid, skor, kalp):
    msb, lsb = (skor >> 8) & 0xFF, skor & 0xFF
    ser.write(paket_olustur(cid, 0x05, [msb, lsb, kalp]))
    print(f">> [Cihaz {cid}] Skor: {skor}, Kalp: {kalp}")

# --- ANA TEST PROGRAMI ---
def main():
    # 1. Port Seçimi
    ports = list(serial.tools.list_ports.comports())
    if not ports:
        print("HATA: Takılı cihaz bulunamadı!"); return
    
    print("\n--- RS-485 BASİT TEST PANELİ ---")
    for i, p in enumerate(ports):
        print(f"[{i+1}] {p.device} - {p.description}")
    
    try:
        secim = int(input("\nPort No seçin: ")) - 1
        ser = serial.Serial(ports[secim].device, 9600, timeout=1)
        target_id = int(input("Hedef Cihaz ID (Örn: 1): "))
    except Exception as e:
        print(f"Bağlantı hatası: {e}"); return

    # 2. Manuel Kontrol Menüsü
    menu = """
    [1] Metin Gönder (Panel 1)
    [2] Metin Gönder (Panel 2)
    [3] Renk Değiştir (0-6)
    [4] Skor ve Kalp Güncelle
    [5] Temizle/Reset (Boş metin)
    [0] Çıkış
    """

    while True:
        print(menu)
        islem = input("İşlem seçin: ")

        if islem == "1":
            txt = input("Metin: ")
            send_text(ser, target_id, 1, txt)
        elif islem == "2":
            txt = input("Metin: ")
            send_text(ser, target_id, 2, txt)
        elif islem == "3":
            idx = int(input("Renk (0-6): "))
            pnl = int(input("Panel (1-3): "))
            send_color(ser, target_id, pnl, idx)
        elif islem == "4":
            s = int(input("Skor (0-9999): "))
            k = int(input("Kalp (0-4): "))
            send_score(ser, target_id, s, k)
        elif islem == "5":
            send_text(ser, target_id, 1, "    ")
            send_text(ser, target_id, 2, "    ")
            print("Paneller temizlendi.")
        elif islem == "0":
            ser.close()
            break
        else:
            print("Geçersiz seçim!")
        
        time.sleep(0.1)

if __name__ == "__main__":
    main()
