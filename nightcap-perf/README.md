# Ayaz • Nightcap Performans

KDE altında Nightcap 0.6.1 Flatpak sürümünü başlatan Rust aracı. KDialog ve Flatpak gerektirir. Sistem sürücülerine, Discord'a ve kalıcı oyun ayarlarına müdahale etmez.

- **Karşılaştırma** mevcut grafik ayarlarını kullanır. Tüm profiller FPS göstergesini açar ve FPS sınırını Roblox'a bırakır.
- **Yayın** Vulkan ve otomatik VSync ile ana iş parçacığında beklerken uyku modunu kullanır. Performans modundaki sistemlerde Nightcap zaten bu şekilde çalışabilir.
- **Rekabetçi** Vulkan kullanır ve VSync'i kapatır. Ekran yırtılması görülebilir.
- Yayın ve Rekabetçi profillerinde küçük dokuların büyütülmesi kapalıdır. Doku sıkıştırma ve yükleme bütçesi açıktır. GameMode otomatik çalışır.

## Ölçüm

Oyun açıkken menüyü tekrar açıp Discord karşılaştırmasını seç. İlk turda ekran paylaşımını kapat, ikincide aç. İstemleri onayladıktan sonra 5 saniye içinde aynı sahneye dön. Her turda 15 saniye boyunca Linux /proc sayaçları okunur. Discord paylaşımı elle yönetilir. FPS değerini oyun içinden ayrıca izle. Ölçüm sırasında süreç değişirse ilgili sonuç gösterilmez.

## Derleme

`cargo build --release --offline` ile derle. `target/release/nightcap-perf share --dry-run` oyunu açmadan komutu gösterir. `measure` tek tur ölçer. `compare` KDialog ile iki turu karşılaştırır.

## Kare süresi ve otomatik profil

**Otomatik**, başlatma anında dört veya daha az mantıksal işlemci kullanılabiliyorsa ya da Discord OpenH264 yardımcısı çalışıyorsa Yayın profilini seçer. Diğer durumlarda Karşılaştırma profilini kullanır. Bu bir başlangıç kuralıdır. OpenH264 süreci tek başına yayın yapıldığını kanıtlamaz.

**Kayıt** Yayın ayarlarıyla Nightcap'in yerleşik Vulkan iz kaydını etkinleştirir. Oyun açılınca menüyü tekrar aç ve iki turlu karşılaştırmayı seç. Bu modda yukarıdaki CPU raporuna kare verisi de eklenir. Sonuçlar yaklaşık 250 ms tamponlama payı içerir. Kayıt diske yazılır ve oyun kapanana kadar büyür. Kısa testlerden sonra oyunu kapat. Bir sonraki kayıt aynı dosyanın üzerine yazar.

**Son kayıt** menüler ve yüklemeler dahil tüm oturumu özetler. CLI karşılığı `nightcap-perf frames ~/.var/app/io.github.CoderDayton.nightcap/cache/nightcap-perf.json`. Ortalama FPS toplam kare aralığı süresinden hesaplanır. En yavaş yüzde bir için en uzun yüzde birlik aralıkların ortalama süresi kullanılır. P99, kare aralıklarının yüzde 99'unun aşmadığı süredir. Ölçülen olaylar Vulkan sunum çağrılarıdır. Monitörde görüntülenen kareler ayrıca sayılmaz.

`bash tests/bench.sh` GPU kullanmadan C++ yazıcısının iki sürümünü yedişer kez çalıştırır, JSON dosyalarını denetler ve yapay verileri Rust okuyucusuyla doğrular. Kaynaktaki C++ değişiklikleri dağıtılan Flatpak'e otomatik olarak eklenmez.

## Yerel performans sürümü

Menüden **Yerel performans sürümü • Oyna** seçildiğinde `io.github.CoderDayton.nightcap//perf` açılır. Bu dal 0.6.1 kaynaklarından derlenen başlatıcıyı ve Nightcap'in Android uyumluluk kitaplığını içerir. Diğer yardımcılar kararlı paketten gelir. Kararlı sürümle aynı kullanıcı verilerini kullanır. Aynı anda yalnızca bir sürüm açık olmalıdır. Yerel sürüm otomatik olarak upstream güncellemelerini almaz.

- `nightcap-perf perf` yerel sürümü Yayın ayarlarıyla açar.
- `nightcap-perf share` kararlı sürümü aynı ayarlarla açar.
- `nightcap-perf perf-record` CPU saatlerini ve grafik çağrılarının ayrı ayrı izlerini atlayıp yalnızca kare aralıklarını kaydeder. Bu hafif kayıt modu Discord karşılaştırmaları içindir. Kararlı sürümün tam kayıt modu ek yük getirdiğinden, iki modu doğrudan hız karşılaştırması için kullanma.
- `MOCKTAIL_DRAG_TRACE=1` uygulama ortamında verilirse sürükleme günlüklerini yeniden açar.

Yerel olarak derlenmiş kodun çalıştığını doğrulamak için `flatpak ps --columns=application,branch` çıktısında Nightcap satırının dalına bak. Normal Nightcap simgesi kararlı sürümü açar. Tarayıcıdaki bağlantılar sistemin önceden tanımlanmış uygulamasına gitmeye devam eder.

## Çok çekirdek ölçümü

15 saniyelik CPU raporu, Nightcap süreçlerinin ölçümün iki ucunda da yaşayan iş parçacıklarını Linux /proc üzerinden ölçer. Yüzde 100 bir mantıksal işlemcinin süresini ifade eder. En yoğun iş parçacığının yüzdesi ve en az yüzde 10 kullanan iş parçacığı sayısı gösterilir. Bunlar fiziksel çekirdek sayısı veya kesin darboğaz teşhisi değildir.

Yerel dal CPU üzerinde çözülen orta boy ETC2 dokularını iş miktarına göre böler. GPU'da çözülen dokularda bu değişiklik etkisizdir. CPU testi için depo kökünde `g++ -std=c++17 -pthread -O2 -Iinclude src/graphics/etc2_decoder.cc nightcap-perf/tests/decoder_bench.cc -o build-perf/decoder-bench` ile derleyip `build-perf/decoder-bench` çalıştırılabilir.

## Masaüstü paneli

Uygulama menüsündeki **Nightcap Performans** ana penceresinden profil ve FPS hedefi seçilir. Seçimler sonraki açılışta hatırlanır. Kayıt seçeneği her açılışta kapalıdır. Son kayıt grafiği tüm kayıt süresini eşit zaman aralıklarına böler. Noktaların üzerinde fareyi gezdirerek ilgili aralığın FPS değerini görebilirsin.

**Ölçüm merkezi** tek tur veya Discord paylaşımıyla iki tur ölçüm yapar. Paylaşımı kendin açıp kapatmalısın. Ölçüme başlamadan önce oyuna dönmek için beş saniye tanınır. Önceki metin menüsü için `NIGHTCAP_BASIC_MENU=1 nightcap-perf` çalıştırılabilir.

Masaüstü arayüzü /usr/bin/python3 ve PySide6 kullanır. gui.py derlemede ikili dosyaya gömülür. Arayüz denetimi için `cargo build --release --offline` ardından `QT_QPA_PLATFORM=offscreen XDG_CONFIG_HOME="$(mktemp -d)" python3 -I tests/preview.py` çalıştırılır.

## Ayaz ve FastFlag

[CHANGES](CHANGES) yerel değişiklikleri özetler. [Nightcap](https://github.com/CoderDayton/nightcap) kaynak kodunun [Apache 2.0 lisansı](../LICENSE) korunur. Ayaz adı bu bağımsız başlatıcıya aittir. Flatpak kimliği ve kayıtlı profil yolları aynıdır.

FastFlag sekmesinde varsayılan seçimler oyuna ek ayar göndermez. MSAA ve çim seçenekleri yalnızca panelden başlatılan yeni oyunlara iletilir. Panel kapanınca seçimler sıfırlanır. [Roblox izin listesi](https://devforum.roblox.com/t/allowlist-for-local-client-configuration-via-fast-flags/3966569) değişebilir. Android istemcisi bu ayarları yok sayabilir.

## Hesap ve kurulum

Ayaz, kullanıcı düzeyindeki Flatpak kurulumlarını gösterir. Kararlı sürüm Nightcap deposundan kurulur ve güncellenir. Performans sürümü için doğrulanan yerel paket ~/.local/share/ayaz/ayaz.flatpak konumundadır. Bu paket değişirse gui.py içindeki SHA-256 değeri de yenilenmelidir. Flatpak ve gerekli çalışma ortamları sistemde bulunmalıdır.

**Giriş yap veya devam et** seçili profille Nightcap’i başlatır. Kayıtlı oturum yoksa Nightcap kendi Roblox giriş penceresini açar. **Nightcap ayarları** aynı kullanıcıya ait ayar penceresini açar. Ayaz oturum bilgilerini kopyalamaz.

## Ayaz Player

Altı standart profil Flatpak ayaz dalını kullanır. Uyumluluk profili orijinal stable dalını açar. Önceki perf dalı yedek olarak korunur. Kullanıcı verileri aynı uygulama kimliğinde kalır. Yerleşik ImageGen ile üretilen görseller ve istemler art dizinindedir. Kurulumda art/fox.png ve art/aurora.png dosyalarını ~/.local/share/ayaz/ altına kopyala. Paket hazırlarken brand-stage.sh betiğini geçici paket dizininde build-finish öncesinde çalıştır.
