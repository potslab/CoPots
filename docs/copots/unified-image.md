# CoPots: единый образ (unified) — что прошивать

Ветка `feat/copots-unified` в клоне `firmwares/copots-unified` — единственный образ, в котором
одновременно есть и визуальная работа, и ambient/PTT. Заменяет `feat/copots-typography`
(только визуал) и `feat/copots-ble-ptt` (только ambient + стендовое состояние D5).

## Что внутри

| Слой | Откуда | Что даёт |
|---|---|---|
| Ambient (A1) | `feat/copots-ble-ptt` @ `e7f7643` | `AmbientCapture`: Off после загрузки, пауза на любом ходе диалога, кольцо 64 КБ / 20 с / 8 сегментов, точка в шапке, один владелец микрофона (`mic_release()`) |
| D4 | `feat/copots-ble-ptt` | `prompt` / `prompt.close` / `prompt.reply`, `notice`, кадр `ambient` в проводе |
| Визуал | `feat/copots-typography` @ `32cdf7d` | маскот 64/96/144/192 + `pick()`, 13 костюмов, типографика ответов, бренд Pots |
| Сессии | `feat/copots-sessions` @ `bbc518a` (внутри typography) | `sessions` / `session` / `session_new`, снимок и его токены, VOL+ короткий/долгий |
| D5 round 2 | `bench/d5-b280ac3` (внутри typography) | teardown при закрытии приложения, runtime SC-гейт |
| Фиксы | typography | 40 КБ главный стек, prime-гейт больше не дедлочит, мост tts, перепривязка |

Языки: только `en` и `ru` (`core/src/i18n.cpp`).

## Как собрано и проверено

```
hg_copots_tests        68/68      (union: 53 ambient/D4 + сессии)
hg_core_tests         807/807
hg_copots_codec_tests   2/2
hg_cjk_tests            4/4
hg_tailtiny_tests       4/4
hg_cores3_board_tests   1/1
pio run -e xiaozhi-cube-154   SUCCESS, RAM 22.3 %, Flash 74.1 %
```

## Образ

| Файл | Размер | sha256 |
|---|---|---|
| `firmware.bin` | 1 506 512 | `4941024c403826104275bfcf99a5fe3342dada65a57b4c3f2cf8a04c1b6fbbda` |
| `bootloader.bin` | 21 232 | `7373ee3ceba200c58313caff17dad6a6c176c79b62e4f968ca24af257ded3646` |
| `partitions.bin` | 3 072 | `f8d64328c1726200064bd950190c7840716125866ca77a075c6e49030f726c92` |
| merged (0x0) | 1 637 584 | `b35ff06968130222fb48261a30e99eeb88acf740933235baa297d2d535fdb660` |

Раскладка merged: `0x0` bootloader, `0x8000` partitions, `0x20000` app (ota_0).
`otadata` (0xf000) не пишется — пустая otadata выбирает `ota_0`.

## Прошить

Штатный путь (PlatformIO сам находит порт):

```
cd sdk/firmware/esp32 && pio run -e xiaozhi-cube-154 -t upload
```

Или одним merged-файлом:

```
esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 write_flash 0x0 CoPots-unified-2026-11-30.bin
```

Прошито 2026-11-30 на кубик `30:ed:a0:c6:ad:9c`: `Hash of data verified`, app 1471 KB в
`ota_0`, 26 % свободно. `status` после прошивки: `name Pots`, `firmware 0.7.1`,
`screen offline`, `paired false`.

Сборка от 2026-11-30 (вечер) несёт три правки поверх первого образа: символ без
глифа больше не рисуется как `?` (`core/src/font_fold.cpp`), из пула CODE убрана
поза `GRR`, из THINK — `LOOK_AROUND` (шла через `Mood::SHOCKED`), из MEDIA —
`HOWL`, а открытый микрофон теперь гасит idle-выходки, пулы и реплику «я тут».

## Что проверить на кубике после прошивки

Порядок и ожидаемые строки — `bench-runbook.md` §5 плюс:

1. Кубик стартует в Ready, в шапке **тёмная** точка (ambient выключен после загрузки).
2. Телефон: Настройки → Companion → «Связать», код на экране кубика.
3. PTT: реплика распознаётся движком, выбранным в Pots; на отказе движка — строка статуса,
   а не подмена другим движком.
4. MCP-подтверждение: карточка на кубике, TALK = да, CANCEL = нет, ответ применяется в Pots.
5. Короткий `VOL+` — список из 8 чатов; выбор подтверждается приходом `history`.
6. Долгий `VOL+` — один `session_new` за удержание.
7. `ambient on` с телефона: точка зелёная, тишина не создаёт сегментов, PTT ставит на паузу.

## Откат

Прошитый слот — `ota_0`; предыдущая прошивка живёт в `ota_1`, если кубик обновлялся по воздуху.
Откат без USB невозможен (OTA-клиента в приложении нет), поэтому прошивать только кабелем.
