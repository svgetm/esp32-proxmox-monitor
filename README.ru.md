[English](README.md) · **Русский**

<h1 align="center">ESP32 Proxmox Monitor</h1>

<p align="center">
  <a href="platformio.ini"><img src="https://img.shields.io/badge/ESP32--C6-8MB-21587d" alt="ESP32-C6"></a>
  <a href="dependencies.lock"><img src="https://img.shields.io/badge/ESP--IDF-5.5.3-b83232" alt="ESP-IDF"></a>
  <a href="src/idf_component.yml"><img src="https://img.shields.io/badge/LVGL-9.2.0-3463a3" alt="LVGL"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache_2.0-287751" alt="License"></a>
  <a href="https://github.com/svgetm/esp32-proxmox-monitor/releases/latest"><img src="https://img.shields.io/github/v/release/svgetm/esp32-proxmox-monitor" alt="Последний релиз"></a>
  <a href="https://github.com/svgetm/esp32-proxmox-monitor/releases/latest"><img src="https://img.shields.io/github/downloads/svgetm/esp32-proxmox-monitor/total" alt="Всего скачиваний релизов"></a>
</p>

<p align="center">
  <a href="screenshots/cover.webp"><img src="screenshots/cover.webp" width="700" alt="ESP32 Proxmox Monitor на сенсорном дисплее Waveshare"></a>
</p>

<p align="center">
  <strong><a href="https://github.com/svgetm/esp32-proxmox-monitor/releases/latest">Скачать последнюю прошивку</a></strong>
</p>

Сенсорная панель для мониторинга одного узла Proxmox VE на плате Waveshare ESP32-C6-Touch-LCD-1.47. Прошивка написана на C с использованием ESP-IDF и собирается через PlatformIO.

Мне хотелось сделать для своего сервера дисплей, как у QNAP TVS-h874. У меня стоит Proxmox VE, поэтому я вынес на экран показатели, ради которых обычно открываю веб-консоль.

## Возможности

- Загрузка процессора, память, корневая файловая система, гостевые системы и сетевой трафик по Wi-Fi.
- Настройка без пересборки прошивки. Параметры сохраняются в NVS и переживают перезагрузку.
- Опрос API продолжается при выключенном экране.

## Фотографии устройства

<table>
  <tr>
    <td align="center" width="33%"><strong>GETLAB</strong><br><a href="screenshots/overview.webp"><img src="screenshots/overview.webp" width="100%" alt="Адрес сервера и имя узла Proxmox"></a></td>
    <td align="center" width="33%"><strong>SYSTEM</strong><br><a href="screenshots/system.webp"><img src="screenshots/system.webp" width="100%" alt="Графики загрузки процессора и использования оперативной памяти"></a></td>
    <td align="center" width="33%"><strong>STORAGE</strong><br><a href="screenshots/storage.webp"><img src="screenshots/storage.webp" width="100%" alt="Занятое место в корневой файловой системе"></a></td>
  </tr>
  <tr>
    <td align="center" width="33%"><strong>GUESTS</strong><br><a href="screenshots/guests.webp"><img src="screenshots/guests.webp" width="100%" alt="Число запущенных и общее число виртуальных машин и контейнеров"></a></td>
    <td align="center" width="33%"><strong>NETWORK</strong><br><a href="screenshots/network.webp"><img src="screenshots/network.webp" width="100%" alt="Скорости приёма и передачи данных с графиком за час"></a></td>
    <td align="center" width="33%"><strong>DEVICE</strong><br><a href="screenshots/device.webp"><img src="screenshots/device.webp" width="100%" alt="IP-адрес платы, уровень сигнала Wi-Fi и время опроса API"></a></td>
  </tr>
</table>

## Оборудование

- Waveshare **ESP32-C6-Touch-LCD-1.47** с 8 МБ flash, дисплеем JD9853 (320 × 172 в альбомной ориентации) и сенсорным контроллером AXS5106L.
- USB-кабель с передачей данных, Wi-Fi 2,4 ГГц с DHCP и доступом к HTTPS API Proxmox (по умолчанию TCP-порт `8006`).

## Установка готовой прошивки по USB

Скачайте объединённый образ из [GitHub Releases](https://github.com/svgetm/esp32-proxmox-monitor/releases/latest) (для v1.1.1 — `proxmox-monitor-v1.1.1.bin`). Подключите плату по USB и выполните команды в PowerShell из каталога загрузки. Понадобится Python.

**Запись полного образа стирает настройки.** Образ перекрывает раздел NVS. Адрес `0x0` используйте только для объединённого образа. Заранее подготовьте данные сети и токен.

```powershell
python -m pip install esptool==4.11.0
$port = Read-Host "USB port"
$image = Read-Host "Path to merged .bin"
python -m esptool --chip esp32c6 --port $port write_flash 0x0 "$image"
```

## Первый запуск

> Настраивайте плату в изолированной доверенной сети. Формы работают по HTTP, а прошивка не проверяет сертификат сервера Proxmox. При вводе с экранной клавиатуры символы пароля Wi-Fi попадают в журнал USB.

1. На экране **SETUP METHOD** выберите способ подключения к Wi-Fi.
   - **DEVICE** показывает до четырёх сетей. Свайп вниз повторяет поиск. Выберите сеть. Повторные касания одной клавиши перебирают символы. Между буквами на одной клавише сделайте паузу в секунду. Нижняя левая клавиша меняет раскладку. Нажмите **OK**.
   - **ACCESS POINT** позволяет ввести SSID и пароль в браузере. Подключитесь к `GETLAB-XXXX` с паролем на дисплее. Оставайтесь в сети, даже если телефон предупредит об отсутствии интернета. Откройте `http://192.168.4.1`, заполните форму и нажмите **Connect**. После перезапуска платы вернитесь в свою сеть.
2. Когда появится **WIFI CONNECTED**, откройте указанный HTTP-адрес из той же локальной сети. Введите адрес сервера (например, `pve.example.com`), порт и точное имя узла (например, `pve`). Порт в URL имеет приоритет над полем порта. Монитор всегда обращается к API по HTTPS.
3. Введите ID и секрет токена из следующего раздела. Нажмите **Save and restart**. Надпись **SETUP COMPLETE** подтверждает сохранение настроек. Плата проверит доступ к API после перезапуска.

## API-токен Proxmox VE

1. В **Datacenter → Permissions → Users** создайте отдельного пользователя, например `monitor@pve`.
2. В **API Tokens** создайте для него токен `display`. Оставьте **Privilege Separation** включённым. Сразу сохраните секрет. В форме платы укажите ID `monitor@pve!display` и отдельно секрет.
3. В **Permissions** выдайте права чтения и пользователю, и токену. Например, назначьте роль `PVEAuditor` на `/nodes/pve` и на `/vms/<vmid>` для каждой нужной VM или CT. Подставьте имя узла и идентификаторы гостей. Токен получает пересечение прав обоих назначений. В счётчики попадают только доступные ему гости.

## Экраны мониторинга

| Экран | Данные |
| --- | --- |
| GETLAB | Адрес сервера Proxmox и имя узла |
| SYSTEM | Графики CPU и RAM, средняя нагрузка за минуту, расход памяти |
| STORAGE | Занятое место и объём корневой файловой системы узла |
| GUESTS | Число запущенных и общее число виртуальных машин QEMU и контейнеров LXC |
| NETWORK | Последние средние скорости RX/TX и до 60 точек RRD за последний час |
| DEVICE | IP платы, уровень сигнала Wi-Fi в дБм и время опроса API в мс |

Между циклами опроса плата ждёт пять секунд. Историю сети она запрашивает при первом опросе и далее каждые шесть циклов. После успешного обновления первые два сбоя подряд дают статус **STALE**, третий — **OFFLINE**.

## Жесты

- Свайп влево открывает следующий экран, вправо — предыдущий.
- Свайп вверх или вниз меняет яркость от 10 до 100% с шагом в 10 процентных пунктов. После перезапуска яркость снова равна 50%.
- Двойное касание выключает экран и подсветку, одиночное включает их.

## Повторная настройка и сброс

<p align="center">
  <a href="screenshots/configuration.webp"><img src="screenshots/configuration.webp" width="500" alt="Выбор сброса настроек Proxmox или всех настроек устройства"></a>
</p>

Удерживайте палец неподвижно на экране мониторинга пять секунд. Нажмите **CANCEL** для выхода или пять раз коснитесь одной из двух кнопок. Плата удалит выбранные настройки и перезапустится.

- **PROXMOX** сохраняет Wi-Fi и снова открывает в локальной сети страницу настройки сервера и токена.
- **FACTORY** удаляет оба профиля и возвращает к выбору способа настройки Wi-Fi. Ни один сброс не отзывает токен в Proxmox.

## Сборка через PlatformIO

Установите PlatformIO Core и выполните команды в PowerShell из корня проекта. В [platformio.ini](platformio.ini) закреплена версия Espressif 32 6.13.0. Для воспроизводимой сборки нужны [dependencies.lock](dependencies.lock), [sdkconfig.defaults](sdkconfig.defaults) и [конфигурация платы](sdkconfig.esp32-c6-devkitc-1).

```powershell
pio run
pio device list
$port = Read-Host "USB port"
pio run -t upload --upload-port $port
```

При текущей [разметке flash](partitions.csv) обычная загрузка через PlatformIO сохраняет NVS. Для приложения выделен один раздел factory. Обновления по воздуху нет. После настройки журнал можно открыть командой

```powershell
pio device monitor --port $port --baud 115200 --dtr 1 --rts 0
```

Чтобы собрать полный USB-образ в Windows, запустите [скрипт сборки](scripts/build-release.ps1). В примере версия задаёт имя файла `dist/proxmox-monitor-v1.1.1.bin` и не меняет версию прошивки.

```powershell
./scripts/build-release.ps1 -Version 1.1.1
```

Скрипт очищает и пересобирает проект, проверяет тип чипа, объём flash 8 МБ и начальный адрес, затем объединяет загрузчик, таблицу разделов и приложение по данным `flasher_args.json`.

## Безопасность и TLS

- **Проверка подлинности сервера отключена.** [PROXMOX_TLS_VERIFY](src/config/app_defaults.h) равен `0`. HTTPS шифрует трафик, но клиент не проверяет цепочку сертификатов и имя сервера. При подмене сервера токен может попасть к постороннему.
- Для собственной сборки с `PROXMOX_TLS_VERIFY=1` укажите публичный сертификат центра сертификации в `PROXMOX_CA_PEM` и подходящее имя сервера в адресе или `PROXMOX_CERT_NAME`. С пустым CA запросы блокируются. Плата ждёт установки времени через SNTP (`pool.ntp.org`). Не встраивайте закрытый ключ. Проверьте `CONFIG_ESP_TLS_INSECURE` и `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY` в обоих файлах конфигурации. По умолчанию оба параметра включены. Убедитесь, что сборка отклоняет недоверенный сертификат и неверное имя сервера.
- Формы настройки работают без аутентификации и HTTPS. Пароль точки доступа предсказуем. На время настройки ограничьте доступ к сети. После сохранения конфигурации и перезапуска веб-сервер отключается.
- NVS не зашифрована. Клавиатура показывает до 12 последних символов пароля. Журнал содержит символы ввода, координаты касаний и параметры сети. Ограничьте физический доступ и не публикуйте необработанные логи.

## Устранение неполадок

- **WIFI FAILED** при настройке означает, что плата не получила IP примерно за 30 секунд и сбросила профили. Проверьте пароль и DHCP. В режиме мониторинга плата повторяет подключение без сброса.
- **Страница настройки недоступна** — откройте текущий адрес с дисплея по HTTP и проверьте изоляцию клиентов Wi-Fi.
- **HTTP 401** — проверьте полный ID, секрет и срок действия токена. **HTTP 403** или неполный список гостей — проверьте права пользователя и токена, а также имя узла.
- **N/A** или **NO HISTORY** — проверьте часовой график трафика узла в Proxmox, статус `RRD HTTP` и число обработанных точек в журнале.

## Лицензия

© svgetm · GetLab. Авторский код распространяется по [лицензии Apache 2.0](LICENSE). Для зависимостей действуют собственные лицензии. См. [уведомления о сторонних компонентах](THIRD_PARTY_NOTICES).
