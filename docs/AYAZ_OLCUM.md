# Ayaz ölçüm rehberi

Bu adımlar Ayaz'ın değişikliklerinin gerçekten fark yaratıp yaratmadığını
oyun içinde ölçmek için. Ölçümleri aynı bilgisayarda, aynı oyun ve aynı
sahnede yap. Her durumu en az iki kez tekrarla.

## Hazırlık

1. Ayaz Başlatıcı → **Hesap ve kurulum**: Ayaz Player ve Uyumluluk paketi
   (upstream Nightcap) kurulu olsun.
2. Ölçüm için sabit bir sahne seç (örneğin bir oyunun lobisi, kamerayı
   oynatmadan). Arka planda tarayıcı ve büyük indirmeler kapalı olsun.
3. Discord açık olsun ama paylaşım kapalı başla.

## 1. Ayaz ve upstream Nightcap karşılaştırması (madde 9)

1. Profil: **Performans**, **Kare sürelerini kaydet** açık. Oyunu başlat,
   sahneye git, 60 saniye bekle, oyunu kapat.
2. **Ölçüm merkezi → Ölçüm geçmişi** listesinde yeni bir kare kaydı görünür.
3. Profil: **Uyumluluk** (upstream Nightcap). Bu profil kare kaydı almaz;
   upstream'de kayıt için Nightcap ayarlarındaki profil izini kullan ya da
   aynı sahnede oyun içi FPS göstergesini not et.
4. Geçmişte iki Ayaz kaydını (ör. FPS sınırı kapalı/açık) seç ve
   **Seçilen iki kaydı karşılaştır**'a bas. Ortalama FPS, en düşük %1 ve P99
   farkı raporda görünür.

## 2. Discord paylaşımı (madde 9)

1. Oyunu **Yayın** profiliyle aç.
2. **Ölçüm merkezi → Discord paylaşımını karşılaştır**. İlk turda paylaşım
   kapalı, ikincide açık. Her turda 5 saniye içinde oyuna dön.
3. Sonuç CPU raporunda iki tur yan yana görünür ve geçmişe eklenir.

## 3. Sabit FPS (madde 10)

1. Profil: **Sabit FPS**, hedef ekranın yenileme hızı (ör. 144) ve kayıt açık.
   60 saniye oyna, kapat.
2. Aynısını **Performans** profiliyle (sınırsız) tekrarla.
3. İki kaydı karşılaştır. Sabit FPS'de ortalama FPS düşebilir; asıl beklenen,
   P99 kare süresinin ve dalgalanmanın (P99 − medyan) azalmasıdır.

ETC2 doku çözme hızı oyun dışında ölçülebilir (GPU gerekmez):

```sh
g++ -std=c++17 -pthread -O2 -Iinclude src/graphics/etc2_decoder.cc \
  nightcap-perf/tests/decoder_bench.cc -o build-perf/decoder-bench
build-perf/decoder-bench
```

## 4. Ölçeklenmiş ekranda fare (madde 11)

Ayaz, 1:1 ekranda fare hareketini dönüştürmeden iletir. Ölçeklenmiş ekranlarda
eski yol kullanılır; yine de elle kontrol et:

1. KDE/GNOME ekran ölçeğini %125 yap, Ayaz'ı aç.
2. Bir oyunda sağ tıkla kamerayı yavaşça ve hızlıca çevir. Kamera takılmadan,
   aynı hızda dönmeli; imleç kenarda takılı kalmamalı.
3. Aynısını %150 ve %100 ile tekrarla. Pencere modu ve tam ekran ayrı ayrı.
4. Sorun görürsen `MOCKTAIL_DRAG_TRACE=1` ile başlatıp günlüğü sakla.

Sonuçları (tarih, profil, ölçek, ortalama FPS, %1, P99) bir yere not et; bir
sonraki Ayaz sürümünde aynı adımlarla tekrar ölç.
