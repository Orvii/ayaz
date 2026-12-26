# Ayaz başlatıcısı

Ayaz Flatpak paketini (`io.github.Orvii.Ayaz`, Nightcap 0.6.1 tabanlı) başlatan Rust aracı. Flatpak gerektirir. Masaüstü paneli PySide6 kullanır; yedek menü KDE'de KDialog, GNOME'da Zenity, ikisi de yoksa terminal kullanır. Sistem sürücülerine, Discord'a ve kalıcı oyun ayarlarına müdahale etmez.

- **Karşılaştırma** mevcut grafik ayarlarını kullanır. Tüm profiller FPS göstergesini açar ve FPS sınırını Roblox'a bırakır.
- **Yayın** Vulkan ve otomatik VSync ile ana iş parçacığında beklerken uyku modunu kullanır. Performans modundaki sistemlerde Nightcap zaten bu şekilde çalışabilir.
- **Rekabetçi** Vulkan kullanır ve VSync'i kapatır. Ekran yırtılması görülebilir.
- Yayın ve Rekabetçi profillerinde küçük dokuların büyütülmesi kapalıdır. Doku sıkıştırma ve yükleme bütçesi açıktır. GameMode otomatik çalışır.

## Ölçüm

Oyun açıkken menüyü tekrar açıp Discord karşılaştırmasını seç. İlk turda ekran paylaşımını kapat, ikincide aç. İstemleri onayladıktan sonra 5 saniye içinde aynı sahneye dön. Her turda 15 saniye boyunca Linux /proc sayaçları okunur. Discord paylaşımı elle yönetilir. FPS değerini oyun içinden ayrıca izle. Ölçüm sırasında süreç değişirse ilgili sonuç gösterilmez.

## Derleme

`cargo build --release --offline` ile derle. `target/release/nightcap-perf share --dry-run` oyunu açmadan komutu gösterir. `measure` tek tur ölçer. `compare` iki turu karşılaştırır. Pencere aracı `AYAZ_DIALOG=kdialog|zenity|terminal` ile seçilebilir.

## Kare süresi ve otomatik profil

**Otomatik**, başlatma anında dört veya daha az mantıksal işlemci kullanılabiliyorsa ya da Discord OpenH264 yardımcısı çalışıyorsa Yayın profilini seçer. Diğer durumlarda Karşılaştırma profilini kullanır. Bu bir başlangıç kuralıdır. OpenH264 süreci tek başına yayın yapıldığını kanıtlamaz.

**Kayıt** Yayın ayarlarıyla Nightcap'in yerleşik Vulkan iz kaydını etkinleştirir. Oyun açılınca menüyü tekrar aç ve iki turlu karşılaştırmayı seç. Bu modda yukarıdaki CPU raporuna kare verisi de eklenir. Sonuçlar yaklaşık 250 ms tamponlama payı içerir. Kayıt diske yazılır ve oyun kapanana kadar büyür. Kısa testlerden sonra oyunu kapat. Bir sonraki kayıt aynı dosyanın üzerine yazar.

**Son kayıt** menüler ve yüklemeler dahil tüm oturumu özetler. CLI karşılığı `nightcap-perf frames ~/.var/app/io.github.Orvii.Ayaz/cache/nightcap-perf.json`. Ortalama FPS toplam kare aralığı süresinden hesaplanır. En yavaş yüzde bir için en uzun yüzde birlik aralıkların ortalama süresi kullanılır. P99, kare aralıklarının yüzde 99'unun aşmadığı süredir. Ölçülen olaylar Vulkan sunum çağrılarıdır. Monitörde görüntülenen kareler ayrıca sayılmaz.

`bash tests/bench.sh` GPU kullanmadan C++ yazıcısının iki sürümünü yedişer kez çalıştırır, JSON dosyalarını denetler ve yapay verileri Rust okuyucusuyla doğrular. Kaynaktaki C++ değişiklikleri dağıtılan Flatpak'e otomatik olarak eklenmez.

## Ayaz paketi ve Nightcap

Ayaz kendi Flatpak kimliğiyle (`io.github.Orvii.Ayaz`) kurulur ve upstream Nightcap ile (`io.github.CoderDayton.nightcap`) yan yana durabilir. İkisinin ayarları ve oturumları ayrıdır. Uyumluluk profili upstream Nightcap'in kararlı dalını açar.

- `nightcap-perf perf` Ayaz'ı Yayın ayarlarıyla açar.
- `nightcap-perf perf-record` CPU saatlerini ve grafik çağrılarının ayrı ayrı izlerini atlayıp yalnızca kare aralıklarını kaydeder. Bu hafif kayıt modu Discord karşılaştırmaları içindir.
- `MOCKTAIL_DRAG_TRACE=1` uygulama ortamında verilirse sürükleme günlüklerini yeniden açar.

Hangi paketin çalıştığını `flatpak ps --columns=application,branch` gösterir.

## Çok çekirdek ölçümü

15 saniyelik CPU raporu, Nightcap süreçlerinin ölçümün iki ucunda da yaşayan iş parçacıklarını Linux /proc üzerinden ölçer. Yüzde 100 bir mantıksal işlemcinin süresini ifade eder. En yoğun iş parçacığının yüzdesi ve en az yüzde 10 kullanan iş parçacığı sayısı gösterilir. Bunlar fiziksel çekirdek sayısı veya kesin darboğaz teşhisi değildir.

Yerel dal CPU üzerinde çözülen orta boy ETC2 dokularını iş miktarına göre böler. GPU'da çözülen dokularda bu değişiklik etkisizdir. CPU testi için depo kökünde `g++ -std=c++17 -pthread -O2 -Iinclude src/graphics/etc2_decoder.cc nightcap-perf/tests/decoder_bench.cc -o build-perf/decoder-bench` ile derleyip `build-perf/decoder-bench` çalıştırılabilir.

## Masaüstü paneli

Uygulama menüsündeki **Ayaz Başlatıcı** ana penceresinden profil ve FPS hedefi seçilir. Seçimler sonraki açılışta hatırlanır. Kayıt seçeneği her açılışta kapalıdır. Son kayıt grafiği tüm kayıt süresini eşit zaman aralıklarına böler. Noktaların üzerinde fareyi gezdirerek ilgili aralığın FPS değerini görebilirsin.

**Ölçüm merkezi** tek tur veya Discord paylaşımıyla iki tur ölçüm yapar. Paylaşımı kendin açıp kapatmalısın. Ölçüme başlamadan önce oyuna dönmek için beş saniye tanınır. Her ölçüm ve her yeni kare kaydı **Ölçüm geçmişi** listesine eklenir (`~/.local/state/ayaz/history.jsonl`). Listeden iki kare kaydı seçip ortalama FPS, en düşük %1 ve P99 farkını görebilirsin. Önceki metin menüsü için `NIGHTCAP_BASIC_MENU=1 nightcap-perf` çalıştırılabilir.

**FastFlag** sekmesindeki **Profili dışa aktar / içe aktar** profil, FPS hedefi, kayıt ve FastFlag seçimlerini bir JSON dosyasına yazar ve geri yükler.

Masaüstü arayüzü /usr/bin/python3 ve PySide6 kullanır. gui.py derlemede ikili dosyaya gömülür. Arayüz denetimi için `cargo build --release --offline` ardından `QT_QPA_PLATFORM=offscreen XDG_CONFIG_HOME="$(mktemp -d)" python3 -I tests/preview.py` çalıştırılır.

## Ayaz ve FastFlag

[CHANGES](CHANGES) yerel değişiklikleri özetler. Ayaz, [Nightcap](https://github.com/CoderDayton/nightcap) tabanlı bağımsız bir derlemedir; Nightcap projesiyle resmî bağlantısı yoktur. Kaynak kodun [Apache 2.0 lisansı](../LICENSE) korunur.

FastFlag sekmesinde varsayılan seçimler oyuna ek ayar göndermez. MSAA ve çim seçenekleri yalnızca panelden başlatılan yeni oyunlara iletilir. Panel kapanınca seçimler sıfırlanır. [Roblox izin listesi](https://devforum.roblox.com/t/allowlist-for-local-client-configuration-via-fast-flags/3966569) değişebilir. Android istemcisi bu ayarları yok sayabilir.

## Hesap ve kurulum

Ayaz, kullanıcı düzeyindeki Flatpak kurulumlarını gösterir. Ayaz Player yerel paketten (`~/.local/share/ayaz/ayaz.flatpak`) kurulur; paket yanındaki `SHA256SUMS` dosyasıyla doğrulanır. Uyumluluk paketi Nightcap deposundan kurulur ve güncellenir.

**Nightcap verilerini aktar** upstream Nightcap'in ayarlarını ve kurulu Roblox istemcisini Ayaz'a kopyalar. Ayaz'da zaten olan dosyalar değiştirilmez. Oturum bilgileri (auth, çerezler, web görünümü, Android uygulama verisi) kopyalanmaz; ilk açılışta yeniden giriş gerekebilir.

Panel günde en fazla bir kez upstream Nightcap'in son sürümünü GitHub'dan sorar ve Ayaz'ın tabanından yeniyse haber verir. `AYAZ_NO_UPDATE_CHECK=1` bu denetimi kapatır.

**Giriş yap veya devam et** seçili profille oyunu başlatır. Kayıtlı oturum yoksa Nightcap'in Roblox giriş penceresi açılır. **Oyuncu ayarları** aynı kullanıcıya ait ayar penceresini açar.

## Kurulum ve sürüm

GitHub sürümündeki `ayaz-<sürüm>-x86_64.tar.gz` arşivini aç ve `./install.sh` çalıştır. Betik `SHA256SUMS` dosyasını denetler, başlatıcıyı `~/.local/bin`, paketi ve görselleri `~/.local/share/ayaz` altına kopyalar. `./install.sh --remove` başlatıcıyı kaldırır.

Sürümler `v*` etiketiyle `.github/workflows/release.yml` tarafından derlenir. `AYAZ_GPG_PRIVATE_KEY` gizli değeri tanımlıysa Flatpak paketi ve `SHA256SUMS` imzalanır. Görseller ve üretim istemleri art dizinindedir.

### Doku işçisi bütçesi

Otomatik doku işçisi seçimi, izin verilen fiziksel çekirdekleri temel alır. Yayın profili üç veya daha fazla fiziksel çekirdekte iki çekirdeklik hesaplama payı bırakır; diğer profiller bir çekirdeklik pay bırakır. Bu bir çekirdek sabitleme işlemi değildir. Elle seçilen 1–8 işçi önceliklidir ve CPU affinity sınırını aşmaz. `AYAZ_TEXTURE_WORKER_RESERVE=2` ile native testlerde aynı politika denenebilir. Gerçek oyun performansı A/B ölçülmelidir.
