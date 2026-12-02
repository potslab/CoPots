# CoPots

Прошивка ESP32-S3 устройства, которое работает в паре с приложением
[Pots](https://github.com/potslab/Pots): держишь кнопку, говоришь, отпускаешь,
на экране кубика появляется распознанный текст, рядом звучит ответ агента.

Это не самостоятельный голосовой помощник и не шлюз к облаку. CoPots берёт
визуальный слой, персонажа Потсика и локальное управление из
[HerPots](https://github.com/pusi-os/herpots), а весь бэкенд отдаёт приложению
Pots на телефоне. Агенты, история, выбор движка распознавания и подтверждения
живут в Pots; кубик показывает и озвучивает то, что решил телефон.

```
CoPots/
├── sdk/firmware/                      прошивка (ESP-IDF + PlatformIO)
├── sdk/firmware/core/src/copots*.cpp  транспорт CoPhone: BLE, PTT, ambient
├── plugin/                            исходный плагин HerPots (CoPots его не использует)
└── docs/copots/                       контракт провода, решения, стендовая приёмка
```

## Что умеет

- **PTT-диалог.** Удержание кнопки начинает запись, отпускание заканчивает
  реплику. Один распознанный запрос уходит в текущий чат Pots, ответ
  возвращается на кубик.
- **Сопряжение через приложение.** Настройки → Companion → «Связать» в Pots,
  код с экрана кубика. Доверенная пара восстанавливается после перезапуска
  кубика без Wi-Fi и без повторного кода.
- **Часы с телефона.** Время и часовой пояс приходят по BLE при подключении,
  сеть на кубике для этого не нужна.
- **Сессии и профили.** До восьми последних чатов, активный отмечен. Долгое
  `VOL+` начинает новый чат без записи и без запроса.
- **Фоновое слушание.** Отдельный режим с индикатором в шапке. Диалог всегда
  имеет приоритет, микрофон в один момент времени принадлежит одному
  владельцу.

Локальные настройки устройства (яркость, громкость, язык, сон, костюм,
анимации) остаются на кубике. Телефон их не перезаписывает.

## Платы

| Плата | env | Что это |
|---|---|---|
| `xiaozhi-cube-154` | `xiaozhi-cube-154` | кубик, 1.54" панель, три кнопки, без тача |
| `zhengchen-154` | `zhengchen-154` | zhengchen, 1.54" панель, CH340 |

Остальные env в `platformio.ini` унаследованы от hermes-gadget-sdk и в CoPots
не проверялись.

## Сборка

Нужен PlatformIO Core; ESP-IDF он подтянет сам. Платформа закреплена в
`sdk/firmware/esp32/platformio.ini`, поэтому сборка не зависит от того, что
лежит в общем слоте `~/.platformio`.

```bash
cd sdk/firmware/esp32

pio run -e xiaozhi-cube-154    # кубик
pio run -e zhengchen-154       # zhengchen
```

Первый прогон скачивает зависимости из `idf_component.yml` в
`managed_components/`. Каталог не хранится в репозитории, его восстанавливает
менеджер компонентов.

## Прошивка

Кубик висит на нативном USB, обычно `/dev/ttyACM0`:

```bash
pio run -e xiaozhi-cube-154 -t upload --upload-port /dev/ttyACM0
```

Zhengchen на CH340, автосброса нет, только ручной BOOT+RST: владелец зажимает
BOOT, тычет RST, отпускает BOOT.

```bash
pio run -e zhengchen-154
esptool.py --chip esp32s3 --port /dev/ttyUSB0 --baud 460800 \
  --before no_reset --after no_reset write_flash -z \
  --flash-mode dio --flash-size 16MB --flash-freq 80m \
  0x0 .pio/build/zhengchen-154/bootloader.bin \
  0x8000 .pio/build/zhengchen-154/partitions.bin \
  0x20000 .pio/build/zhengchen-154/firmware.bin
```

Смещения: bootloader `0x0`, таблица разделов `0x8000`, приложение `0x20000`.
Ловушки записи и порядок BOOT+RST описаны в
`docs/copots/ble-acceptance.md` и `docs/firmware-state-2026-11-23.md`.

## Тесты

Хост-тесты ядра собираются без платы, обычным CMake:

```bash
cd sdk/firmware
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release
cmake --build build/host -j8
./build/host/hg_core_tests
```

Счёт берите из кода возврата и из вывода (`[ ok ]` против `[FAIL]`), а не из
хвоста лога: последний собравшийся бинарник печатает `all passed` и прячет
упавший.

## Документация

| Файл | О чём |
|---|---|
| `docs/copots/wire-contract.md` | сверка контракта CoPhone между прошивкой и приложением |
| `docs/copots/capabilities.md` | граница возможностей первой поставки |
| `docs/copots-decisions.md` | журнал решений D1–D7 |
| `docs/copots/ble-acceptance.md` | стендовая приёмка на кубике |
| `docs/copots/stt-engine.md` | какой движок распознавания используется и почему |
| `docs/copots/unified-image.md` | что входит в единый образ |

Где живут ветки и как коммит доезжает до GitHub: `docs/github-sync.md`.

## Лицензия

GPL-3.0-or-later. Прошивочная основа и плагин происходят из
[hermes-gadget-sdk](https://github.com/Adolanium/hermes-gadget-sdk) (MIT),
персонаж Потсик перенесён из PotsCharm (GPL-3.0), что совместимо с GPL.
Атрибуция и происхождение файлов: `NOTICE.md` и `LICENSE`.