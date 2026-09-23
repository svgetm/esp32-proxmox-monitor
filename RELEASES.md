# Подготовка выпусков

## Текущие артефакты

Команда `pio run` создаёт в `.pio/build/esp32-c6-devkitc-1/`:

- `bootloader.bin`;
- `partitions.bin`;
- `firmware.bin` — приложение;
- `flash_args` и `flasher_args.json` с параметрами и адресами для текущей сборки.

`pio run -t upload --upload-port <PORT>` использует эти файлы для первоначальной прошивки или восстановления. Для единого файла `proxmox-monitor-vX.Y.Z-factory.bin` следует объединять именно перечисленные артефакты через `esptool merge_bin`, читая адреса из сгенерированных `flash_args` или `flasher_args.json`. Адреса нельзя переносить вручную между разными таблицами разделов.

Для текущей таблицы сборка сообщает адреса `0x0`, `0x8000` и `0x10000`. После `pio run` текущий factory-образ можно создать так:

```powershell
$version = "1.0.0"
$build = ".pio/build/esp32-c6-devkitc-1"
New-Item -ItemType Directory -Force dist | Out-Null
python -m esptool --chip esp32c6 merge_bin --flash_mode dio --flash_freq 80m --flash_size 8MB `
  -o "dist/proxmox-monitor-v$version-factory.bin" `
  0x0 "$build/bootloader.bin" 0x8000 "$build/partitions.bin" 0x10000 "$build/firmware.bin"
```

Команду следует сверять с `flash_args` после каждой смены таблицы разделов. `esptool` можно запускать из окружения PlatformIO или отдельной установки.

Текущая сборка использует значения из созданного build output: bootloader, таблицу разделов и приложение. NVS-данные пользователя не входят в factory-образ, поэтому чистое устройство запускает setup mode.

## OTA

Текущий `partitions.csv` не поддерживает OTA. В нём есть NVS, `phy_init` и один раздел приложения `factory` размером 4 МБ; разделов `otadata`, `ota_0` и `ota_1` нет.

Перед реализацией OTA нужна новая таблица для 8 МБ флеш-памяти с отдельным NVS, `otadata` и двумя равными OTA-слотами, каждый из которых вмещает приложение с запасом. После перехода `firmware.bin` станет основой для `proxmox-monitor-vX.Y.Z-update.bin`, предназначенного для записи в неактивный OTA-слот средствами ESP-IDF OTA API.

После внедрения OTA и успешной сборки файл обновления можно именовать так:

```powershell
Copy-Item "$build/firmware.bin" "dist/proxmox-monitor-v$version-update.bin"
```

Смена таблицы разделов является миграцией разметки. Её нужно выполнять factory-прошивкой или отдельной процедурой обновления, а не обычным OTA приложения. Раздел NVS следует сохранить с постоянными адресом и размером либо заранее экспортировать и восстановить конфигурацию. Текущая реализация provisioning хранит настройки отдельно от приложения, поэтому после корректно спроектированной OTA-разметки они смогут переживать обновления прошивки.
