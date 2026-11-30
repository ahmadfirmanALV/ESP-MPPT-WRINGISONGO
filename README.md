# EASUN 6048 Display Bus Sniffer — ESP32-S3

Firmware Arduino/PlatformIO untuk membaca telemetri dari jalur serial internal antara controller EASUN 6048 dan display. Firmware berjalan sebagai sniffer pasif: UART ESP32 menerima data status, lalu task terpisah menangani Wi-Fi dan pengiriman cloud.

## Jalur komunikasi

Implementasi ini membaca UART display internal, bukan port Modbus/RS485. Pada jalur display, display meminta status dan controller membalas dengan frame status. Firmware ini hanya mendengarkan balasan tersebut; firmware tidak mengirim polling atau perintah konfigurasi.

Pengaturan bawaan:

- UART1, 9600 baud, 8N1
- RX ESP32 GPIO18
- TX ESP32 tidak digunakan (`MPPT_TX_PIN = -1`); biarkan jalur TX ESP32 tidak tersambung ke bus
- Pembacaan dimulai sebelum task Wi-Fi/captive portal berjalan

Pastikan pin yang dipilih memang membawa balasan controller ke display dan level logikanya sesuai untuk ESP32. Periksa urutan pin konektor pada unit Anda; jangan mengandalkan nomor pin konektor tanpa mengukurnya atau mencocokkannya dengan dokumentasi board.

## Frame status yang didecode

Format transport yang didokumentasikan untuk frame status adalah:

| Byte | Arti |
|---:|---|
| 0 | Start `0x7D` |
| 1 | Panjang payload, `16` (`0x10`) untuk status |
| 2 | Jenis frame, `3` untuk status |
| 3–7 | Belum dipetakan |
| 8–9 | Tegangan baterai, big-endian, skala 0,1 V |
| 10–11 | Tegangan PV, big-endian, skala 0,1 V |
| 12–13 | Arus baterai, big-endian, skala 0,1 A |
| 14 | Suhu controller |
| 15–17 | Status mentah; maknanya belum diverifikasi |
| 18 | Checksum: jumlah byte 1 sampai 17 modulo 256 |
| 19 | Stop `0x0D` |

Parser memeriksa panjang frame, jenis status, checksum, stop byte, dan batas kewajaran nilai. Frame valid selain status dilewati. Field `power` merupakan perkiraan daya sisi baterai (`tegangan baterai × arus baterai`), bukan pengukuran daya masukan panel PV.

Jika perlu melihat frame mentah, ubah `MPPT_RAW_FRAME_LOG_EVERY` di `include/config.h` dari `0` menjadi interval log. Contoh: `1` mencetak setiap frame status dengan checksum valid, termasuk frame yang kemudian gagal batas kewajaran nilai.

## Task FreeRTOS

| Task | Core | Fungsi |
|---|---:|---|
| `Task_MPPTReader` | 1 | Membaca UART, merakit frame, memeriksa checksum, lalu mengantrekan frame lengkap |
| `Task_MPPTDecoder` | 1 | Mendecode frame status, menyimpan byte status mentah, dan memperbarui telemetri |
| `Task_Watchdog` | 1 | Mendaftarkan dirinya ke TWDT, memberi makan watchdog, memantau data dan LED |
| `Task_WiFi` | 0 | Menjalankan WiFiManager dan pemulihan koneksi; portal tidak memblokir pembacaan UART |
| `Task_ThingSpeak` | 0 | Mengirim snapshot telemetri yang masih segar |
| `Task_MQTT` | 0 | Menerbitkan JSON jika `ENABLE_MQTT` aktif |

Frame lengkap dipindahkan dari task pembaca ke task decoder melalui queue FreeRTOS berkapasitas delapan frame. Pemisahan ini menjaga pembacaan UART tetap ringan dan memberi ruang untuk menambahkan decoder frame lain tanpa mengubah penangkap serial. Data telemetri bersama dilindungi mutex. Ukuran stack di konfigurasi dinyatakan dalam byte sesuai FreeRTOS ESP-IDF.

Task MPPT reader, decoder, monitor, ThingSpeak, dan MQTT mendaftarkan serta memberi makan TWDT dari task masing-masing. Task Wi-Fi mendaftar setelah captive portal selesai, karena portal dapat menunggu sampai timeout; task monitor tetap memberi makan TWDT selama itu.

Data tidak dikirim ke ThingSpeak/MQTT jika belum ada frame status valid atau jika frame terakhir lebih tua daripada `MPPT_DATA_STALE_TIMEOUT_MS`.

## Konfigurasi

Salin template credential lalu isi nilai lokal Anda:

```powershell
Copy-Item include/secrets.example.h include/secrets.h
```

`include/secrets.h` diabaikan oleh Git. Jangan commit file tersebut. Edit `include/config.h` untuk pengaturan firmware non-rahasia:

- `MPPT_RX_PIN`: pin RX yang terhubung ke jalur balasan controller
- `ENABLE_THINGSPEAK`, `THINGSPEAK_CHANNEL_ID`
- `ENABLE_MQTT`, broker, dan topik MQTT
- `MPPT_RAW_FRAME_LOG_EVERY`: log frame untuk pemetaan field tambahan

WiFiManager memakai access point konfigurasi `ESP32S3-EASUN-CONFIG`. Password AP dibaca dari `secrets.h`. Sambungkan ponsel ke AP tersebut lalu buka portal konfigurasi. Portal berjalan pada task Wi-Fi; pembacaan MPPT tetap berjalan selama portal menunggu.

Sebelum mengaktifkan ThingSpeak, isi `THINGSPEAK_CHANNEL_ID` di `config.h` dan `THINGSPEAK_WRITE_APIKEY` di `secrets.h`. MQTT nonaktif secara default; set `ENABLE_MQTT` di `config.h` ke `true` untuk mengaktifkannya. Kredensial MQTT juga disimpan di `secrets.h`.

Mapping ThingSpeak:

1. Tegangan baterai (V)
2. Tegangan PV (V)
3. Arus baterai (A)
4. Perkiraan daya pengisian sisi baterai (W)
5. Suhu controller
6. Jumlah frame status valid
7. Free heap ESP32 (KB)
8. RSSI Wi-Fi (dBm)

Contoh payload MQTT:

```json
{
  "vbat": 54.2,
  "vpv": 85.6,
  "battery_current": 25.4,
  "battery_power_estimate": 1376.68,
  "temp": 38,
  "pkts": 1284,
  "drops": 3,
  "status_raw": [0, 0, 46],
  "rssi": -65,
  "free_heap": 184320,
  "uptime_sec": 3600
}
```

`status_raw` berisi byte frame 15–17. Field tersebut sengaja tidak dinamai mode/error sebelum artinya dikonfirmasi dari capture unit yang digunakan.

## Referensi protokol

- [krahabb/esphome-easun-6048](https://github.com/krahabb/esphome-easun-6048)
- [MirecX/easun6048](https://github.com/MirecX/easun6048)
- [frankB415/easun6048_display_sniffer](https://github.com/frankB415/easun6048_display_sniffer)

Referensi tersebut mendokumentasikan hasil reverse engineering untuk keluarga controller yang kompatibel. Cocokkan dump hex dengan display dan firmware controller Anda sebelum memberi arti baru pada byte yang masih mentah.
