# Karoq eko gösterge

Skoda Karoq 2.0 TDI (2020) için küçük bir **ekonomik sürüş ekranı**. Anlık yakıt tüketimini,
yolculuk ve depo ortalamasını renkle gösterir; yakıt kesikken (motor freni) "bedava km" sayar.
Veriyi OBD soketindeki ELM327 adaptörden Bluetooth ile okur.

## Donanım

- **ESP32-2432S028R** ("Cheap Yellow Display"): 2.8" 320x240 dokunmatik ekran, microSD yuvası
- **Vgate iCar Pro 2S** (ELM327 uyumlu, klasik Bluetooth)
- microSD kart (FAT32, en fazla 32 GB)

## Klasörler

| Klasör | İçerik |
|---|---|
| `gauge/` | Asıl gösterge yazılımı (PlatformIO) |
| `gauge/lib/trip/` | Hesap motoru (saf C++, bilgisayarda da derlenir) |
| `gauge/test_host/` | Bilgisayar testleri (kayıt tekrar oynatma, arıza kodu çözücü) |
| `logger/` | İlk aşamada araçtan ham veri toplayan yazılım |
| `tools/` | Python araçları: kayıt analizi, karta USB'den kayıt oynatma, font üretimi |

## Kurulum

```
python -m pip install --user platformio
cd gauge
copy src\secrets.example.h src\secrets.h     (Linux/Mac: cp)
```

`src/secrets.h` içine kendi adaptörünün Bluetooth adresini ve ekranın WiFi şifresini yaz.
Adres boş kalırsa adla bağlanmayı dener. Sonra kartı USB ile bağla:

```
python -m platformio run -t upload
```

## Nasıl çalışır

- Yakıt debisi motor beyninden UDS `22 111A` ile okunur (L/h). Bu adres VAG EA288 dizelde
  denendi; başka motorlarda farklı olabilir.
- Renk, sürücünün kendi ortalamasına göre: %10'dan iyi yeşil, ±%10 beyaz, kötü turuncu.
- Kontak kapanınca ekran 3 dk WiFi erişim noktası açar ("Karoq-Eko", 192.168.4.1):
  yolculuklar, depo ortalamaları, arıza kodları, akü voltajı, CSV indirme ve kablosuz güncelleme.
  Sonra derin uykuya geçer.
- Arıza kodları **yalnızca okunur, asla silinmez**.

## Uyarı

Kişisel bir hobi projesidir. Aracın OBD soketine bağlanan her şeyi kendi sorumluluğunuzda kullanın;
sürüş sırasında ekranla uğraşmayın.

## Lisans

MIT, bkz. `LICENSE`. `gauge/src/fonts/` içindeki fontlar Roboto'dan üretildi (Apache 2.0).
