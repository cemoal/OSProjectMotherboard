# OSProjectMotherboard

Çalışan bir exe'yi seç, bilgisayarının işlemcisini, belleğini, ekran kartını ve diskini o anda ne kadar kullandığını 3B bir anakart üzerinde canlı izle.

![Ortada 3B anakart, sağda izlenen chrome.exe'nin CPU, RAM, GPU ve disk değerleri](docs/ekran.png)

*Görüntü `--mock=amd` örnek sistemiyle alındı. Donanım, exe'ler ve değerler uydurmadır, bir bilgisayardan okunmadı.*

Windows ve Linux'ta çalışır. C++20, Raylib ve Dear ImGui ile yazıldı. Ölçülen, tahmin edilen ve sembolik olan değerler ekranda birbirinden ayrılır.

**Denemek için:** Windows'ta WSL2 varsa [paketleri kurup](#wsl2-windows-üzerinde-ubuntu) `run_wsl.bat` dosyasını çalıştır. Derlemeden denemek için [hazır Windows exe'si](#hazır-windows-exesi) var. `--mock` seçeneği hiçbir şey ölçmeden örnek bir sistem gösterir.

## Özellikler
- **Açılışta Exe Seçimi:** Program "Hangi exe'yi izlemek istersin?" ekranıyla açılır. Çalışan exe'ler RAM kullanımına göre sıralanır, aynı adlı süreçler tek satırda toplanır, Windows'un kendi süreçleri altta durur. Ada göre arayıp tıkla, ya da ok tuşları ve `Enter` ile seç. "Seçmeden genel görünüme geç" veya `ESC` ekranı kapatır. Sol üstteki "İzlenen exe" düğmesi listeyi yeniden açar. `--exe`, `--view` veya `--replay` ile başlatınca bu ekran çıkmaz.
  - İlk açılışta üç adımlık kısa bir tur gelir, atlanabilir ve kendiliğinden bir daha çıkmaz. Seçim ekranındaki "Kısa turu göster" onu tekrar başlatır.
- **Exe'nin Anakarttaki Yolculuğu:** Bir exe seçince CPU, RAM, GPU, G/Ç, iş parçacığı ve sayfa hatası değerleri sağ panelde görünür. RAM, exe'nin yalnızca kendine ait sayfalarıdır; başka programlarla paylaştıkları üstüne gelince yazar. Altındaki eğriler son 2 dakikayı, ortalamayı ve en yüksek ölçümü gösterir. "Anakarttaki yolculuğunu izle" düğmesi diskten okuma, RAM ayırma, CPU planlama, çekirdekte çalışma ve varsa GPU'ya çizim adımlarını kart üzerinde sırayla gösterir. Değerler ölçümdür, adımların sırası ve hızı semboliktir. Yeni açılan exe'ler haber verilir, istersen kapatabilirsin.
- **3D İnteraktif Anakart Sahnesi:** Parçalar, çalıştığı bilgisayarda algılanan donanıma göre çizilir: çekirdek sayısı ve türü, L3 parçaları, RAM yuvaları, ekran kartı, diskler ve kasa türü.
- **Gerçekçi görünüm:** Tek lambanın yumuşak gölgeleri, metal yansımaları, bakır yolları ve küçük parçalarıyla devre kartı. Veri, yollarda ışık darbesi olarak akar; ölçülmeyen akış içi boş gri küp, tahmini akış tel küre olarak kalır. Kareler uzun süre yavaş kalırsa gölgeler kendiliğinden sadeleşir.
- **Tıkla & Yakınlaş (Drill-Down):**
  - **CPU:** Fiziksel çekirdekler, üzerlerindeki iş parçacıkları, P ve E çekirdekleri, ayrı L3 parçaları, frekans, context switch/s ve IRQ/s. Bir çekirdeğe girince birimleri açılır, oradan **ALU → tam toplayıcı kapıları**, **yazmaçlar → flip-flop kapıları** ve **MMU / TLB** devrelerine inilir. Toplayıcının A, B ve Cin girişleri tıklanarak değiştirilebilir. Bayraklar x86 kurallarına uyar, flip-flop yalnızca saatin yükselen kenarında değişir. MMU görünümü TLB isabetini, tablo yürüyüşünü ve diske giden ile gitmeyen sayfa hatasını ayrı gösterir. Çekirdeğin içi semboliktir, ölçülmez.
  - **RAM:** Algılanan yuvalar (DIMM, SODIMM veya karta lehimli yongalar) üzerinde **128 bloklu 3D bellek haritası** *(işletim sistemi, uygulamalar, sayfa önbelleği, boş)*. Blokların sayısı ölçülen kullanıma göre değişir, yerleri semboliktir. Bir bloğa tıklayınca yonganın içine inilir: **yonga (bank grupları ve banklar) → bank (satır ve sütunlar) → tek hücre (transistör ve kondansatör)**.
  - **GPU:** Karta girince yonga açılır. Birim adları üreticiye göre değişir (NVIDIA: GPC ve SM, AMD: Shader Engine ve CU, Intel: Render Slice ve Xe çekirdeği). Sayılar yayımlanmış belgelerden veya kartın sürücüsünden gelir. Model tanınmıyorsa genel bir yonga çizilir ve "sembolik" diye işaretlenir. Tümleşik GPU işlemcinin içinde gösterilir, GPU yoksa yuva boş kalır. Tek tek birimlerin kullanımı okunamadığı için oradaki akış semboliktir.
  - **Diskler:** NVMe, SATA SSD, HDD ve USB ayrı çizilir. Okuma/yazma MB/s, IOPS, kuyruk derinliği ve sıcaklık. SSD'lerde denetleyiciye veya NAND yongasına tıklayınca içine inilir: **denetleyici**, **NAND (düzlem ve bloklar) → blok (sayfalar) → tek hücre (SLC, MLC, TLC, QLC)**.
  - **Chipset / VRM:** VRM ve yonga seti sıcaklığı ile fan hızları yalnızca Linux'ta, sürücü sensörü adıyla bildiriyorsa okunur. Diğer durumlarda "okunamıyor" yazar. RAM ve yonga seti yollarının trafiği hiçbir sistemde okunmaz, oradaki akış semboliktir.
- **Von Neumann Darboğazı:** Çekirdek, önbellekler, ortak yol ve RAM arasındaki istekleri adım adım gösterir, önbelleksiz hal ile karşılaştırır. Anakart, CPU ve bellek yolu panellerinden ya da izlenen exe'nin altındaki düğmeden açılır. Akış ve gecikmeler ölçüm değil, kaynaklı örnek değerlerdir (`src/core/memory_path.hpp`). RAM bekleme süresi exe başına okunmaz.
- **Kayıt ve Geri Sarma:** Son 10 dakikanın ölçümleri bellekte tutulur. Alt satırdaki "Geri sar" ile o ana dönüp oynatabilir, duraklatabilir, 0.1x ile 4x arasında hız seçebilir ve zaman çizgisinde gezebilirsin. Çizgideki üçgenler açılan exe'leri gösterir. Kayıt oynarken görünümün çevresinde "KAYIT, canlı değil" yazar. Değerler iki ölçüm arasında değişmez, aradaki hareket temsilîdir. Kayıt sırasında izlenmeyen exe'nin CPU, GPU ve G/Ç değeri yoktur.
  - "Kaydet" ile dosyaya yazılır, "Kayıtlar" ile açılır. Başka bilgisayarın kaydı o bilgisayarın donanımını gösterir. Dosyalar yalnızca yerelde durur: Linux ve WSL'de `~/.local/share/OSProjectMotherboard/recordings`, Windows'ta `%LOCALAPPDATA%\OSProjectMotherboard\recordings`. Çalışan exe'lerin adlarını içerdiği için paylaşmadan önce bunu düşün.
- **İki Exe'yi Karşılaştırma:** İzlenen exe'nin altındaki "Başka bir exe ile karşılaştır" listesinden ikincisini seç. İkisi aynı anda ve aynı süre boyunca ölçülür, değerleri yan yana, yolları kartta ayrı renklerle görünür. Aynı işi `--exe=firefox.exe --compare=notepad.exe` seçenekleri yapar.
  - "Uğramadı" yalnızca ölçülen değer yazılan süre boyunca hep sıfırsa görünür, okunamayan değer "Ölçülemedi" diye ayrılır. Çalışan her exe CPU ve RAM kullandığı için CPU sıfırsa "Boşta" yazar.
  - Farklı adlı iki exe'de aynı adlı bütün süreçler toplanır. Aynı exe'nin iki kopyası PID ile ayrılır.
  - Windows'ta okuma/yazma sayısı dosya, ağ ve aygıtı birlikte içerir. Bu yüzden "G/Ç" diye yazılır, disk uğranmış sayılmaz.
  - Kayıt aynı anda tek exe'nin ölçümünü tutar, bu yüzden kayıt oynarken karşılaştırma yapılamaz.
- **Exe'nin İçi:** İzlenen exe'nin altındaki üç düğme iç ayrıntıyı açar. `--exe=firefox.exe --detail=threads` (veya `dlls`, `tree`) aynı işi yapar.
  - **İş parçacıkları:** Hangisinin en çok çalıştığı, bir çekirdeğe göre yüzde ve bekleyenlerin neyi beklediği. Windows'ta bir iş parçacığının hangi çekirdekte çalıştığı okunmaz ve öyle yazılır. Linux'ta son çalıştığı işlemci gösterilir.
  - **DLL'ler:** Yüklü kitaplıklar işlerine göre gruplanır. Açıklama dosyanın kendi sürüm bilgisinden gelir, yoksa "Dosyada açıklama yok" yazar. Linux kitaplıklarında böyle bir bilgi bulunmaz.
  - **Süreç ağacı:** Exe'yi kim başlattı, exe kimleri başlattı. Numarası başka sürece geçmiş bir başlatan gösterilmez.
  - Yalnızca açık bölüm okunur (iş parçacıkları 2, ağaç 3, DLL'ler 20 saniyede bir), kapalıyken hiçbir şey okunmaz. Başka sürece kod eklenmez, yetki yükseltilmez. Erişim vermeyen süreç için "okunamadı" yazar. WSL'de DLL listesi .NET'in `Process.Modules` özelliğinden alınır, 32 bit süreçlerde eksik kalır ve bu ekranda yazar.
  - Bu ayrıntılar kayda yazılmaz, geri sararken "kayıtta yok" görünür.
- **Çapraz Platform Gerçek Telemetri Katmanı:**
  - **Windows Native (Win32 + SMBIOS + PDH + DXGI + NVML):** Anakart, BIOS, kasa türü ve bellek yuvaları SMBIOS'tan, çekirdek yapısı ve önbellekler `GetLogicalProcessorInformationEx`'ten, bütün diskler ve GPU'lar sistemden okunur. NVIDIA değerleri NVML'den, AMD ve Intel değerleri Windows'un GPU sayaçlarından gelir.
  - **Linux Native:** `/proc`, `/sys`, `hwmon`, udev'in bellek kaydı ve DRM sürücüsü. AMD kartlarda yük, VRAM, sıcaklık, güç, saat ve fan; Intel'de yalnızca saat hızı okunur. NVIDIA için NVML kullanılır.
  - **WSL2:** Donanım bilgisi ve canlı değerler Windows tarafından alınır. P ve E çekirdeklerinin ayrımı burada sayılardan çıkarılır ve öyle yazılır.
  - Okunamayan değer uydurulmaz, "okunamıyor" yazar. Sıcaklık, güç ve saat hızı yükten hesaplanmaz.
  - **Saat hızı ve güç:** Windows'ta gerçek saat hızı ve varsa işlemcinin enerji sayacı, Linux'ta `cpufreq` ve okunabiliyorsa RAPL. Enerji sayacı her Windows bilgisayarında yoktur, Linux'ta çoğu zaman yalnızca root okuyabilir.
  - **Kendi yükü:** Ölçümler çizimden ayrı bir iş parçacığında yapılır. Programın ve Windows'u okuyan yardımcılarının işlemci yükü anakart panelinde yazar.
  - **`--mock` modu:** Ölçüm yapmadan uydurma bir örnek sistemi gösterir. Profiller: `nvidia`, `amd`, `intel`, `laptop`, `laptop-iris`, `laptop-gtx`, `gtx970`, `server`, `unknown`, `multi`, `dual` (2 işlemci, 4 ekran kartı), `quad` (4 işlemci). Örnek: `--mock=dual`. Bunlar gerçek donanım denemesi değildir.

- **Parçaların adı, görevi ve markası:** Fareyle karttaki bir parçanın üstüne gelince ne olduğu, ne işe yaradığı ve markası yazar. Tıklayınca yaklaşır ve panelde açıklaması çıkar. "Adlarını kartta göster" kutusu veya `--view=parts` bütün adları çizer. Marka yalnızca parça bunu bildiriyorsa yazar: işlemci, ekran kartı ve kartı üreten firma, RAM, disk, anakart, yonga seti (anakartın adından), ses ve ağ yongası. Kondansatör, direnç, bobin, konnektör, pil ve VRM kendini tanıtmaz, onlarda "okunamaz" yazar.
- **Birden fazla işlemci ve ekran kartı:** Algılanan her işlemci kendi soketi, kendi RAM yuvaları ve kendi yüküyle çizilir, her ekran kartı ayrı durur. Birine tıklayınca içi açılır. CPU panelindeki "İşlemciler" listesi veya `--socket=1 --view=cpu` ikinci işlemciyi, `--gpu=1` ikinci ekran kartını açar.

## Kontroller
- **Sol Tık:** 3D bileşene odaklan / yakınlaş
- **Sağ Tık + Sürükle:** Kamera yörüngesini (orbit) döndür
- **Mouse Tekerleği:** Yakınlaştır / Uzaklaştır
- **Orta tuş + Sürükle** (veya `Shift` + sağ tuş) ve **`W` `A` `S` `D`:** Kartın üzerinde kaydır
- **`ESC`:** Bir üst görünüme dön
- **`0`:** Anakart Genel Görünüm
- **`1`–`5`:** CPU, RAM, GPU, SSD, Chipset hızlı odak
- **`Tab`:** Sağ paneli gizle / göster
- **Yolculukta boşluk ve sol/sağ ok:** oynat/duraklat, önceki/sonraki adım
- **Kayıt oynarken boşluk ve sol/sağ ok:** oynat/duraklat, önceki/sonraki ölçüm

## Arayüz

- **Sol şerit:** parçalar arasında gezinme ve canlı değerler. Yanında `~` ya da `tahmini` yazan değer doğrudan okunmaz.
- **Sağ panel:** izlenen exe ve seçili parçanın ayrıntıları. `Tab` ile gizlenir ve geri gelir.
- **Alt satır:** en son olay. "Tüm olaylar" kaydın tamamını açar.
- **Renkler:** her renk bir parçayı gösterir (CPU mavi, RAM mor, GPU mercan, disk yeşil, anakart altın). Yazı ölçeği, renkler ve ortak bileşenler `src/ui/style.cpp` içindedir.

## Hazır Windows exe'si
Derleme aracı kurmadan denemek için: GitHub'da **Actions** sayfasından en son yeşil çalışmayı aç, alttaki **Artifacts** bölümünden `OSProjectMotherboard-windows` dosyasını indir, zip'i çıkar ve exe'yi çalıştır. İndirmek için GitHub'a giriş yapmak gerekir, GitHub dosyayı 90 gün sonra siler. Exe çalışmak için başka dosya istemez. Yanındaki `LICENSE.txt` ve `THIRD_PARTY_LICENSES.txt` lisans metinleridir, exe'yi paylaşırken onları da ver. Şimdiye kadar yalnızca GitHub'ın sanal Windows makinesinde çalıştırıldı, gerçek bir bilgisayarda denenmedi.

Exe imzasızdır. Akıllı Uygulama Denetimi açık olan bilgisayarda çalışmaz; korumayı bunun için kapatma, WSL2 sürümünü kullan. Kapalıysa SmartScreen bir kez uyarabilir.

## Derleme

### Linux (Ubuntu / Debian / VM)
```bash
sudo apt update
sudo apt install -y build-essential cmake ninja-build git \
    libgl1-mesa-dev libx11-dev libxcursor-dev libxrandr-dev libxinerama-dev libxi-dev

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/OSProjectMotherboard
```
*(Simülasyon modunu zorlamak için `./build/OSProjectMotherboard --mock` çalıştırabilirsin. Bütün seçenekler: `--help`.)*

### WSL2 (Windows üzerinde Ubuntu)
Windows güvenlik ayarlarına dokunmadan çalışan yol budur. Yukarıdaki paketleri Ubuntu içinde kur. Sonra `run_wsl.bat` dosyasını çalıştır. Proje klasörünü kendisi bulur ve ilk açılışta `~/mb_build` içine derler. Varsayılan dışında bir dağıtım için `MB_DISTRO` değişkenini ayarla. Baştan yapılandırmak için `.\run_wsl.ps1 -Rebuild`. Windows'taki exe'ler PID bazında izlenir. Çizim, WSL ekran kartını sunuyorsa Mesa'nın `d3d12` sürücüsüyle GPU'da yapılır. Sorun olursa `GALLIUM_DRIVER=llvmpipe` ile işlemciye dönebilirsin, ama bu işlemciyi çok yorar.

### Windows (MSYS2 UCRT64)
> Akıllı Uygulama Denetimi açıksa bu yol büyük olasılıkla çalışmaz, önce aşağıdaki bölümü oku.

1. MSYS2 UCRT64 terminalinde araçları kur:
   ```bash
   pacman -S --needed mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-gcc
   ```
   CMake, Raylib ve ImGui'yi sabitlenmiş sürümleriyle kendisi indirir.
2. Proje klasöründe `run_windows.bat` dosyasını çalıştır. Betik `build\windows` içine derler ve uygulamayı başlatır. MSYS2 `C:\msys64` dışında kuruluysa önce `MSYS2_ROOT` değişkenini ayarla. Simülasyon için `run_windows.bat --mock`.

Aynı işi elle yapmak için MSYS2 UCRT64 terminalinde:
```bash
cmake -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows
./build/windows/OSProjectMotherboard.exe
```

#### Akıllı Uygulama Denetimi
Windows 11'in bu koruması, tanımadığı imzasız programları engeller. Burada derlenen `OSProjectMotherboard.exe` ve MSYS2'nin `ninja.exe` dosyası da imzasızdır. Tek bir uygulamaya izin verme seçeneği yoktur.

- **Açık bırakırsan:** WSL2 yolunu kullan.
- **Kapatmak istersen:** Karar senindir, projedeki hiçbir betik bu ayarı değiştirmez. Yeri: Windows Güvenliği > Uygulama ve tarayıcı denetimi > Akıllı Uygulama Denetimi.
- **Riski:** Kapalıyken yalnızca bu proje değil, tanınmayan bütün imzasız programlar bu denetimden geçmeden çalışabilir.
- **Geri açma:** Eski Windows 11 sürümlerinde yeniden açmak için Windows'u sıfırlamak gerekir. Kapatmadan önce [Microsoft'un açıklamasından](https://support.microsoft.com/windows/smart-app-control-faq-285ea03d-fa88-4d56-882e-6698afdb7003) kendi sürümünü kontrol et. Yeniden açınca uygulama tekrar engellenebilir.

## Testler
Pencere açmayan testler derlemeyle birlikte gelir. Derledikten sonra tek komutla çalışır:
```bash
ctest --test-dir build --output-on-failure
```
`run_wsl.bat` ile derlendiyse klasör `~/mb_build` olur. Testler açılıştaki exe seçimini ve turu, kayıt dosyasını, oynatmayı, PID bazlı açılış ve kapanış takibini, bir saniyelik ortalamaları, tanınmayan donanımı, birden fazla işlemci soketini, iki exe'nin karşılaştırmasını, exe'nin iç ayrıntısını, RAM ve SSD'nin içini, yolculuğun kesintisiz ilerlemesini, ALU bayraklarını, flip-flop'u, adres çevirisini ve okunamayan değerlerin uydurulmadığını denetler. `provider`, `pair` ve `detail_live` testleri çalıştıkları bilgisayarı gerçekten ölçer.

`.github/workflows/build.yml` aynı testleri GitHub'ın Linux ve Windows makinelerinde çalıştırır (MSVC ve MSYS2). Bunlar ekran kartı ve sensörü olmayan sanal makinelerdir, gerçek bir kullanıcı bilgisayarında denemenin yerini tutmaz.

Geçişleri kare kare görmek için: `--film=klasör --to=gpu,unit,board` (RAM ve SSD için `ramchip,rambank,ramcell,controller,nand,nandblock,nandcell`) her geçişin 32 karesini klasöre yazar.

## Bilinen sınırlar
- Anakart planı şematiktir. Yuvaların ve yongaların yeri modele göre değişmez.
- Diskin adında marka yazmıyorsa parça numarasından bulunur (`CT500P3PSSD8` → Crucial). Tabloda olmayan numaralarda yalnızca model yazar (`src/core/brands.cpp`).
- Ekran kartını üreten firma tabloda yoksa "okunamıyor" yazar.
- Küçük parçalar, bakır yolları, kablolar, soğutucuların biçimi ve ekran kartındaki fan sayısı süstür, bilgisayardan okunmaz. Karttaki açılış kodu göstergesi okunamadığı için "--" yazar.
- Dizüstünün ayrı bir yerleşimi vardır. Pil, fan sayısı, ısı boruları, yan portlar ve kablosuz ağ kartı semboliktir, bunlar okunmaz. Pil doluluğu da okunmaz. Gerçek bir dizüstünde denenmedi.
- Tümleşik Intel GPU'ların çoğu aynı adı taşıdığı için model işlemci adından bulunur. İşlemci tabloda yoksa veya kaynaklar çelişiyorsa genel yonga çizilir (`src/core/intel_igpu.cpp`).
- RAM'in ve SSD'nin içi okunmaz. RAM'de yalnızca tür (DDR4, DDR5 gibi) ölçülür, bank düzeni o türün ×8 yongalı standart düzenidir. SSD denetleyicisindeki akış diskin ölçülen okuma ve yazmasıdır. Satırlar, bitler, bloklar, sayfalar ve kanal sayısı semboliktir. Denetleyici modeli, DRAM önbelleği ve hücre türü "okunamıyor" yazar.
- HDD, USB ve türü bilinmeyen disklerin içi gösterilmez.
- En çok 4 işlemci ve 8 ekran kartı çizilir, fazlası "+N daha" diye yazar.
- Çok soketli çizim yalnızca örnek sistemlerle (`dual`, `quad`) denendi, gerçek bir çok soketli bilgisayarda denenmedi.
- İşlemciler arasındaki yolun trafiği, bir ekran kartının veya diskin hangi işlemciye bağlı olduğu ve bir exe'nin hangi işlemcide çalıştığı okunmaz. Exe'nin yolculuğu sembolik olarak ilk işlemciden geçer.
- RAM yuvasının hangi işlemciye ait olduğu yuva adından çıkarılır. Ad bunu söylemiyorsa "tahmini" yazar.
- Tablosu olmayan GPU modellerinde birim sayısı yalnızca sürücü söylüyorsa gerçektir (NVIDIA, Linux'ta AMD ve i915).
- Doğrudan Linux'ta (WSL olmadan) süreçler 1,5 saniyede bir taranır, daha kısa yaşayanlar görünmez. Süreç adları 15 harfte kesilir.
- Windows'ta işlemci, SSD, VRM ve yonga seti sıcaklığı ile fan hızları okunmaz, çünkü bunlar çekirdek sürücüsü ister.
- WSL'de bir exe'nin sayfa hatalarından kaçının diskten okunduğu bilinmez. Bütün sistemin sayısı RAM panelindedir.
- Sürüm 3 ve öncesi kayıtlar açılır. İçlerindeki tahmini sıcaklık ve güç değerleri gösterilmez.
- macOS desteklenmez, orada yalnızca simülasyon açılır.

## Sonraki Geliştirme Adımları (Yol Haritası)
1. **Intel GPU yükü (Linux):** i915 ve xe sürücülerinin perf sayaçlarından okuma.
2. **Kart ve disklerin soketi:** Hangi ekran kartının ve diskin hangi işlemciye bağlı olduğunu okuma.
3. **eBPF Olay İzleyici:** Gerçek zamanlı `page_fault`, `nvme_io_latency`, `irq_handler` olaylarını doğrudan canlı Event Feed'e aktarma.
4. **3D Modeller (glTF):** Prosedürel blokların yanına opsiyonel gerçekçi 3D anakart/bileşen modelleri.

## Kullanılan kütüphaneler
CMake bunları derlerken indirir, depoda kopyaları yoktur:
- [Raylib](https://github.com/raysan5/raylib) 5.5 (zlib lisansı)
- [Dear ImGui](https://github.com/ocornut/imgui) (MIT lisansı)
- [rlImGui](https://github.com/raylib-extras/rlImGui) (zlib lisansı), içindeki Font Awesome Free yazı tipiyle (SIL OFL 1.1)

## Lisans
Bu proje [MIT lisansı](LICENSE) ile yayımlanır. Yukarıdaki kütüphaneler kendi lisanslarına bağlıdır, metinleri [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt) dosyasındadır.
