# EASUN 6048 Display Bus Gateway — ESP32-S3

Firmware Arduino/PlatformIO untuk membaca telemetri dan menyiapkan perintah setting MQTT pada jalur serial internal EASUN 6048. Task FreeRTOS memisahkan reader, decoder, writer, Wi-Fi, dan layanan cloud.

## Jalur komunikasi

Implementasi ini memakai UART display internal, bukan port Modbus/RS485. Display meminta status/konfigurasi dan controller membalas. ESP menerima frame dari controller, mendecode status, dan menyimpan frame konfigurasi mentah agar satu setting dapat diubah tanpa menimpa setting lain.

Pengaturan bawaan:

- UART1, 9600 baud, 8N1
- RX ESP32 GPIO18
- TX ESP32 belum digunakan (`MPPT_TX_PIN = -1`); write fisik nonaktif secara default
- Pembacaan dimulai sebelum task Wi-Fi/captive portal berjalan

Untuk write, ESP TX nantinya berbagi jalur display-TX menuju RX papan MPPT. Referensi krahabb menyarankan keluaran open-drain dan resistor seri 10 kΩ agar dua TX tidak saling melawan. Verifikasi jalur dan level logika pada unit sebelum mengisi `MPPT_TX_PIN`; nomor pin konektor tidak seragam antarboard.

## Frame status dan konfigurasi

Frame status menggunakan format transport:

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

Frame konfigurasi tipe `2` dipetakan sementara sebagai sembilan byte konfigurasi. Perintah Set memakai tipe `1` dengan blok konfigurasi yang sama dan checksum transport yang sama. Urutan byte dan kode enum baterai masih provisional; semua frame konfigurasi mentah dicetak sebagai `[MPPT CONFIG RAW]` agar hasil uji bisa dipakai mengonfirmasi pemetaan.

Parser memeriksa panjang frame, checksum, stop byte, dan batas kewajaran status. Field `power` merupakan perkiraan daya sisi baterai (`tegangan baterai × arus baterai`), bukan pengukuran daya masukan panel PV. `MPPT_RAW_FRAME_LOG_EVERY` mengatur log frame status; frame konfigurasi dicetak terpisah.

## Task FreeRTOS

| Task | Core | Fungsi |
|---|---:|---|
| `Task_MPPTReader` | 1 | Membaca UART, merakit frame, memeriksa checksum, lalu mengantrekan frame lengkap |
| `Task_MPPTDecoder` | 1 | Mendecode status dan konfigurasi, menyimpan byte mentah, memperbarui telemetri |
| `Task_MPPTWriter` | 1 | Mengambil setting dari antrean, membuat frame Set, dan memeriksa readback |
| `Task_Watchdog` | 1 | Mendaftarkan dirinya ke TWDT, memberi makan watchdog, memantau data dan LED |
| `Task_WiFi` | 0 | Menjalankan WiFiManager dan pemulihan koneksi; portal tidak memblokir pembacaan UART |
| `Task_ThingSpeak` | 0 | Mengirim snapshot telemetri yang masih segar |
| `Task_MQTT` | 0 | Menerbitkan telemetri, snapshot setting, serta hasil command |

Frame lengkap dipindahkan dari reader ke decoder lewat queue FreeRTOS delapan frame. Command setting MQTT masuk ke queue terpisah; hanya `Task_MPPTWriter` yang menulis TX. Writer mempertahankan delapan setting lain dari blok konfigurasi terakhir yang dibaca. Data bersama dilindungi mutex.

## Command setting MQTT

Dashboard mengirim satu payload ke topic `easun6048/cmd`. Pilihan tetap menggunakan kode tanpa angka kedua:

| Payload | Setting |
|---|---|
| `1A` | Set1 battery type: SEL |
| `1B` | GEL |
| `1C` | FLD |
| `1D` | USE / user-defined |
| `1E` | LI / lithium |
| `2A` | Set2 system voltage: 12 V |
| `2B` | 24 V |
| `2C` | 36 V |
| `2D` | 48 V |
| `2E` | AUTO |
| `3=14.4` | Set3 EQU, tegangan per referensi 12 V |
| `4=14.4` | Set4 BST |
| `5=13.8` | Set5 FLD |
| `6=13.2` | Set6 BST_R |
| `7=11.1` | Set7 LDV |
| `8=12.6` | Set8 LRV |
| `9=7` | Set9 Load Mode, contoh 7 jam |

Set3–Set8 saat ini menerima 8.0–16.0 V dengan langkah 0.1 V pada basis referensi 12 V. Set9 menerima angka bulat 0–24. Contoh nilai di atas mengikuti tabel manual; nilai tersebut bukan rekomendasi untuk baterai tertentu. Sesuaikan charging voltage dengan spesifikasi baterai.

Hasil command diterbitkan ke `easun6048/cmd/result`, termasuk status `dry_run`, `sent`, `confirmed`, atau `timeout` dan frame hex. Snapshot konfigurasi mentah diterbitkan retained ke `easun6048/settings/raw` dengan sembilan byte dan label sementara.

Write fisik nonaktif untuk fase pemetaan:

- `MPPT_TX_PIN = -1`
- `ENABLE_MPPT_WRITE = 0`
- `MPPT_WRITE_DRY_RUN = 1`

Dalam mode ini ESP menyiapkan dan menerbitkan frame, tetapi tidak mengirimnya ke controller. Setelah peta byte dan jalur hardware dikonfirmasi, isi GPIO TX yang benar, set `ENABLE_MPPT_WRITE` ke `1`, lalu set `MPPT_WRITE_DRY_RUN` ke `0`. Referensi krahabb meminta TX ESP berbagi bus secara open-drain dengan resistor seri; penulis belum menguji implementasinya pada ESP32.

## Konfigurasi lain

Salin template credential lalu isi nilai lokal Anda:

```powershell
Copy-Item include/secrets.example.h include/secrets.h
```

`include/secrets.h` diabaikan oleh Git. Jangan commit file tersebut. Edit `include/config.h` untuk pin, broker, feature toggles, dan interval. MQTT aktif di konfigurasi saat ini; kredensial broker dibaca dari `secrets.h`.

WiFiManager memakai access point konfigurasi `ESP32S3-EASUN-CONFIG`. Password AP dibaca dari `secrets.h`. Sebelum memakai ThingSpeak, isi `THINGSPEAK_CHANNEL_ID` di `config.h` dan `THINGSPEAK_WRITE_APIKEY` di `secrets.h`.

## Referensi protokol

- [krahabb/esphome-easun-6048](https://github.com/krahabb/esphome-easun-6048)
- [MirecX/easun6048](https://github.com/MirecX/easun6048)
- [frankB415/easun6048_display_sniffer](https://github.com/frankB415/easun6048_display_sniffer)
- [ICharger MPPT 6048 manual](https://amsanelectronics.com/wp-content/uploads/2023/04/icharger_mppt_6048_manual.pdf)

Referensi tersebut membantu menyusun transport dan nama setting. Cocokkan dump hex, angka layar, dan firmware controller unit Anda sebelum mengaktifkan write fisik.
