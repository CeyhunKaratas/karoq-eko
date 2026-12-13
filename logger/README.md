# Karoq Logger v0.1

ESP32 CYD (2.8" ILI9341) + Vgate iCar Pro 2S ile Skoda Karoq 2.0 TDI'dan veri toplar.
Amaç: yakıt debisi adres adaylarını sürüşte doğrulamak ve ekran yazılımını masa başında
geliştirmek için gerçek kayıt elde etmek.

## Yükleme

1. microSD kartı (FAT32, en fazla 32 GB) karta tak.
2. Kartı USB-C ile bilgisayara bağla.
3. Bu klasörde:
   ```
   python -m platformio run -t upload
   ```
   Port bulunamazsa kartın sürücüsü eksik olabilir (CH340 veya CP2102 USB-seri çipi).

USB seri porttan izlemek için:
```
python -m platformio device monitor
```

## İlk açılış

- 2,5 sn renk testi: dört şerit soldan sağa KIRMIZI, YEŞİL, MAVİ, BEYAZ olmalı.
  Renkler yazılarla uyuşmuyorsa `platformio.ini` içinde `CYD_INVERT_COLORS=1` yapılır.
- Ardından Bluetooth taraması (10 sn). Adında vlink/obd/icar/vgate/elm geçen ilk cihaza
  bağlanır ve adresini hatırlar.
- **Telefonda Car Scanner adaptöre bağlıysa ESP32 bağlanamaz.** Telefonun Bluetooth'unu kapat.
- Bağlanırken PIN olarak sırayla 1234, 0000, 6789 denenir; çalışan PIN hatırlanır (`#BT_PIN_OK`).
- Bağlı değilken ekrana dokununca (BT TARA) 10 sn tarama yapılır ve cihaz listesi çıkar.
  Dokunulan cihaz adaptör olarak kaydedilir. Panel rezistif: kalemle ya da biraz bastırarak dokun.

## DID taraması

Açılıştan sonra motor çalışıyor (devir > 500) ve araç duruyorsa **bir kez** `22 1000`–`22 12FF`
aralığının tamamı sorulur (768 adres, ~1 dk). Bu sırada üst şeritte `DID 320/768 +45`
(ilerleme / olumlu cevap) görünür, LED camgöbeği yanar. Bitene kadar araç hareket ettirilmemeli.
Kayıtta `sweep` adlı satırlar; `#SWEEP_START` / `#SWEEP_END` arası.
Amaç: aday adreslerin hiçbiri tutmazsa yakıt debisini kayıttan bulmak.

## LED

| Renk | Anlamı |
|---|---|
| Kırmızı | Bluetooth bağlantısı yok |
| Mavi | Adaptör bağlı, ECU cevap vermiyor (kontak kapalı?) |
| Yeşil yanıp sönme | Kayıt yapılıyor |

## Ekran

- Üst satırlar: BT cihazı, ELM sürümü, kayıt dosyası ve satır sayısı, döngü hızı (Hz), hata sayısı.
- Sarı sütun: aday UDS adresleri. **Rölantide ~0,9 L/h gösteren adres doğrudur.** "yok" = araç desteklemiyor.
- Camgöbeği sütun: hesaplanan debiler (MAF + lambda, püskürtme miktarı + devir).

## Kayıt formatı

`/log_NNNN.csv`, her açılışta yeni dosya. Satır başına: `t_ms,cmd,name,raw,value`

- `raw` her zaman ELM'in ham cevabıdır; formül yanlış olsa bile sonradan yeniden hesaplanır.
- `#` ile başlayan satırlar olaylardır (BT_SEEN, INIT, DISABLED, ECU_LOST, ECU_BACK…).
- Dosya saniyede bir diske yazılır; kontak kapanıp güç aniden giderse en fazla ~1 sn kaybolur.

## Doğrulama sürüşü

1. Kontak aç, LED yeşil yanıp sönene kadar bekle.
2. Skoda'da "Başlangıçtan itibaren" sayacını sıfırla.
3. 10-15 dk sür: şehir içi + bekleme, birkaç kez gazdan ayak çekip süzülme, biraz sabit hız.
4. Sonda Skoda ekranının fotoğrafını çek, SD karttaki son `log_NNNN.csv`'yi gönder.
