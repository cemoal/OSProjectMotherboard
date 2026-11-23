# OSProjectMotherboard

Anakart üzerindeki canlı donanım ve işletim sistemi olaylarını **3D interaktif görünüm** ile gözlemlemeye yönelik saf **C++20 + Raylib + Dear ImGui** uygulaması.

## Özellikler (MVP)
- **3D İnteraktif Anakart Sahnesi:** CPU soketi, 4 RAM DIMM slotu, PCIe x16 GPU, M.2 NVMe SSD, Chipset/VRM ve bileşenler arası akan canlı veri yolları.
- **Tıkla & Yakınlaş (Drill-Down):**
  - **CPU:** Çekirdek başına canlı 3D kullanım/sıcaklık sütunları, frekans, context switch/s ve IRQ/s.
  - **RAM:** Fiziksel DIMM slotları üzerinde canlı **128 bloklu 3D bellek haritası** *(Kernel Slab, Application Heap, OS Page Cache, Active Page Fault, Free)*.
  - **GPU:** PCIe link, saat hızı, sıcaklık, güç ve 3D VRAM doluluk blokları.
  - **NVMe SSD:** Okuma/yazma MB/s, IOPS, kuyruk derinliği ve sıcaklık.
  - **Chipset / VRM:** VRM & PCH sıcaklıkları, fan RPM ve PCIe veri yolu yoğunluğu.
- **Çapraz Platform Telemetri Katmanı:**
  - **Linux (Native & VM):** `/proc/stat`, `/proc/meminfo`, `/proc/vmstat`, `/proc/diskstats`, `/sys/devices/system/cpu` ve `/sys/class/hwmon` üzerinden gerçek zamanlı okuma. VM ortamında bulunmayan fiziksel sensörler için otomatik fallback.
  - **Windows / `--mock` modu:** 3D sahne ve arayüz geliştirmesi için gerçekçi canlı simülasyon.

## Kontroller
- **Sol Tık:** 3D bileşene odaklan / yakınlaş
- **Sağ Tık + Sürükle:** Kamera yörüngesini (orbit) döndür
- **Mouse Tekerleği:** Yakınlaştır / Uzaklaştır
- **`0` veya `ESC`:** Anakart Genel Görünüm
- **`1`–`5`:** CPU, RAM, GPU, SSD, Chipset hızlı odak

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
*(Simülasyon modunu zorlamak için `./build/OSProjectMotherboard --mock` çalıştırabilirsin.)*

### Windows (MSYS2 UCRT64)
MSYS2 UCRT64 terminalinde:
```bash
pacman -S --needed mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-gcc git
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/OSProjectMotherboard.exe
```

## Sonraki Geliştirme Adımları (Yol Haritası)
1. **SMBIOS / `dmidecode`:** Gerçek fiziksel DIMM slot bilgisi (DDR4/5, MHz, üretici).
2. **GPU Gerçek Telemetri:** AMD `amdgpu` DRM sysfs & NVIDIA NVML entegrasyonu.
3. **eBPF Olay İzleyici:** Gerçek zamanlı `page_fault`, `nvme_io_latency`, `irq_handler` olaylarını doğrudan canlı Event Feed'e aktarma.
4. **3D Modeller (glTF):** Prosedürel blokların yanına opsiyonel gerçekçi 3D anakart/bileşen modelleri.
