# CoPots: контракт провода CoPhone — сверка производителя и потребителя

Статус: артефакт задачи D1 (`t_a4bd30a5`, исполнитель `pifiya`). Документ описательный:
архитектурных решений не содержит, референсы не изменены, ничего не закоммичено. Расхождения
перечислены как проверяемые факты (§14); выбор между вариантами — за ведущим (§16).

Дата сверки: 2026-11-27. Все цитаты — `файл:строка` на указанных в §1 коммитах.

## 0. Метод

1. Исходники прочитаны напрямую; каждый байт контракта подтверждён обеими сторонами
   (прошивка-кубик ↔ приложение-телефон), а не текстом документации.
2. Символы предварительно найдены в codebase-memory MCP (`potscharm`, `pots`), затем проверены
   по исходникам: индексы построены 2026-11-13, то есть **старше** текущих HEAD PotsCharm
   (2026-11-16) и Pots (2026-11-26). Граф использован только как указатель, истина — файлы.
3. Хеши сняты `sha256sum` и `git hash-object` (git-blob, SHA-1) — см. §1.
4. Ничего не запускалось на железе и не собиралось: все утверждения — статические.
   Что требует измерения, помечено в §16.

Команды воспроизведения:

```bash
cd /run/media/al/ARCHIVE/code/pusi
sha256sum firmwares/PotsCharm/src/cophone_ble.cpp \
          apps/pots/composeApp/src/androidMain/kotlin/com/pusios/pots/companion/cophone/CoPhoneGatt.kt
git hash-object firmwares/PotsCharm/src/cophone_ble.cpp
git -C firmwares/PotsCharm log -1 --format='%H %ad'
git -C apps/pots log -1 --format='%H %ad'
diff apps/pots/composeApp/src/androidMain/kotlin/com/pusios/pots/companion/cophone/CoPhoneUuids.kt \
     /run/media/al/ARCHIVE/code/PixelTag-App/android/app/src/main/java/dev/pixeltag/app/cophone/CoPhoneUuids.kt
```

## 1. Источники и хеши

| Роль | Путь | Коммит | sha256 | git blob |
|---|---|---|---|---|
| Кубик: провод, привязка, auth, VAD | `firmwares/PotsCharm/src/cophone_ble.cpp` | `60e0e508` (2026-11-16) | `38425d366514365cb2105c9bacc3dd4af15d44924fbcb6c9476dd22e3cb550ef` | `2cf8e22ad0d80b69451ff53ac2fe27c70daec3e6` |
| Кубик: Opus 16 кГц/60 мс, очереди | `firmwares/PotsCharm/src/voice.cpp` | `60e0e508` | `fe1954e06cf46ad788027fef151d29a39b88b91518f9fbd0c5f925da230ffb0e` | `4f748dd4fc1687dab028b72435f2be1fa0800614` |
| Кубик: скан и тап кандидата | `firmwares/PotsCharm/src/detection.cpp` | `60e0e508` | `ed6dcd38d4e390cf88fb844acdaa932a74c0ec16ad6b7987100761855ae82a74` | `7de5a1d34cdefdcea89a3e77e5ce525310c7ca57` |
| Кубик: экран/JSON-парсер | `firmwares/PotsCharm/src/ui_cophone.cpp` | `60e0e508` | `79a6f2d814cb82b0e4332a17fd92fa0b2344833f905c3c2bb212920879ea119a` | `2c5db738353ccc6d9ed0e48047df9fed0fbd3c2f` |
| Кубик: аудиоконстанты | `firmwares/PotsCharm/include/voice.h` | `60e0e508` | `96d291d507adc732e55a52b3edae30df1ef59b63a806bfc25df1e38aa7e79e76` | `cedae7bafb891ae2c5cc213d92d1bead31ed7932` |
| Кубик: описание протокола (doc) | `firmwares/PotsCharm/docs/COPHONE-PROTOCOL.md` | `60e0e508` | `fcb32792411754f658d8ff85e1d4e96fbccc0ff1571e4bf72e1fbd248bcda02f` | `5e9e1a39b28e0b74dfac2303c72cbe0361703d71` |
| Телефон: контроллер/привязка | `apps/pots/composeApp/src/androidMain/kotlin/com/pusios/pots/companion/CompanionController.kt` | `5e3b9ee6` (2026-11-26) | `a9cd8977a720e3f7ea75960a53cb92f94807426596bbaf3d14ed9585b5e7a4c5` | `196a15eb6f379a6e918ffbd3cb00988643c98fdf` |
| Телефон: GATT-сервер, фрейминг | `.../companion/cophone/CoPhoneGatt.kt` | `5e3b9ee6` | `4538a150245d16cf7264a76d18f43396d0406dc58aa5c338b1d5cbb37b958ca3` | `5cda4e26393b47d1ed29c68feac40e633176228a` |
| Телефон: UUID/опкоды | `.../companion/cophone/CoPhoneUuids.kt` | `5e3b9ee6` | `fce81235c0ab5e2a2f97d9622df3d566611c463e7014da6bf5097bde3e0ec46b` | `8c9326f70e9f5bc023ed99aee198ae6fc987909d` |
| Телефон: X25519/HKDF/HMAC | `.../companion/cophone/CoPhoneCrypto.kt` | `5e3b9ee6` | `7cff8659882598c745c2d81269ef1f72cfd4c3cee0f1c41eca7ca0d10fad3488` | `46467af2985b9dfd8b8525429d1872eaadbd1e94` |
| Телефон: диалог, JSON, пейсинг | `.../companion/cophone/CoPhoneDialog.kt` | `5e3b9ee6` | `6a152515939c6c007652e22b92abe2dab77ad3f5f0e23ef3ed85b56408cced35` | `a701ac6bb724aade30c41d2df3fd05eb3e6ed7bc` |
| Телефон: Opus encode/decode | `.../companion/cophone/CoPhoneOpus.kt` | `5e3b9ee6` | `2801060da87863809baa4f40ebb954ac0c2b1d04f278662b72984d62bae3e021` | `66c2cedca3162fe708dcfc08bf90c00dedab36a6` |
| Телефон: bond/настройки | `.../companion/cophone/CoPhonePrefs.kt` | `5e3b9ee6` | `48a9619c0ca4f442f93e98f0d8beeef4de07fbdfddd59faf22e518180634fecc` | `12b5541dd7d9729cba6d47c1907a762b1afcbd43` |
| Телефон: STT | `.../companion/cophone/CoPhoneAsr.kt` | `5e3b9ee6` | `7c370651cac55655721416e332711d1910f5ef0b33cc42e5d372589ed9ccfbea` | `b07c5f08b95a57b3131d000f72058942a2c15b70` |
| Телефон: TTS→Opus | `.../companion/cophone/CoPhoneTts.kt` | `5e3b9ee6` | `9080ca9674af176f0a177019096c4a7d5f849dad30cce68d44250a83eeb225c3` | `e282fcf7abaf00d9c20b503f7863d46f01618160` |
| Телефон: экран Companion | `apps/pots/composeApp/src/commonMain/kotlin/com/pusios/pots/ui/settings/CompanionSettingsSection.kt` | `5e3b9ee6` | `a69e07573461522dff546fd3abd527201704d39375e0f0f43c3d590c4f2ab987` | `b6b12d836d3370399a9a56f92e8b4645c98039ac` |
| База CoPots: App-события записи | `CoPots/sdk/firmware/core/src/app.cpp` | `f43fb795` (2026-11-27) | `4a509a1388bce3297175a0648286149be715d3f639e14201cfd7e72ebae2ce38` | `dfbbc338e7ad0363a038c980e0e5ac6a0bb75c67` |
| База CoPots: аудиопорт I2S | `CoPots/sdk/firmware/esp32/main/port_audio.cpp` | `f43fb795` | `84b07351426a1eab00da5378a4ab163ae021711ee585e0d00d2c857c242094d6` | `33ba869c558fd685aa5bfbd8def4041fc8028274` |
| База CoPots: Opus-декодер | `CoPots/sdk/firmware/esp32/main/port_opus.cpp` | `f43fb795` | `7c276bc5e7ca21f71881043435c7d4a50d45827ba09c871a5158a0bdc43372b1` | `1dbb0326fdfee1186ce4508b6260006a20503d2b` |
| База CoPots: PhoneLink (не CoPhone) | `CoPots/sdk/firmware/esp32/main/port_ble.cpp` | `f43fb795` | `86f6d20504f1afa16a3a417e351ac315d2f40ab8be75b73db3a9a2cb8386ca1c` | `987cb64bb8f0ba74bfcf3ebd145a14ddd509acbe` |
| База CoPots: граница транспорта | `CoPots/sdk/firmware/core/include/hg/hal.hpp` | `f43fb795` | `1e2c875d600fc61017b1b7147c85ce2256180415bf6b12a95c7481711641dcd9` | `5a5aafc5a834aaf0667b35c096d06cfd32257f47` |
| База CoPots: сборка платы | `CoPots/sdk/firmware/esp32/main/main.cpp` | `f43fb795` | `b710762a42fc9d1d50ca99dd150fca1e3974775719f930009577ffe69b51c75b` | `785a73e2fc749b760cfc822429eb7488f189bebd` |
| Референс-происхождение (телефон) | `/run/media/al/ARCHIVE/code/PixelTag-App/android/app/src/main/java/dev/pixeltag/app/cophone/CoPhoneUuids.kt` | `7fbfbaac` (2026-10-23) | — | — |
| Референс-происхождение (прошивка) | `firmwares/PotSquad/src/cophone_ble.cpp` | `d8526de` (2026-10-23) | `6c42be1c2b46ae8e1cc41cf5e9436bca492d4b64247f5cd398658895023bab2a` | — |

`firmwares/herpots/sdk/firmware/core/src/app.cpp` и `CoPots/.../core/src/app.cpp` совпадают
побайтово (`4a509a13…`) — импорт базы точен; то же для `port_audio.cpp` (`84b07351…`).

## 2. Роли и байты провода

- Телефон — **GATT server (peripheral)**, кубик — **GATT client (central)**: `CoPhoneGatt.kt:17-25`,
  `cophone_ble.cpp:429-430`, `COPHONE-PROTOCOL.md:11`.
- Сервис и характеристики (значения совпадают во всех трёх реализациях — PotsCharm
  `cophone_ble.cpp:24-28`, Pots `CoPhoneUuids.kt:12-16`, PixelTag `CoPhoneUuids.kt:12-16`;
  Pots-файл отличается от PixelTag только строкой `package`, проверено `diff`):

| Характеристика | UUID | Свойства на телефоне | Направление |
|---|---|---|---|
| SERVICE | `8f4b8c1e-9d2a-4c5e-b6f0-1a2b3c4d5e01` | primary | — |
| AUDIO_UP `…e02` | `…5e02` | `WRITE_NO_RESPONSE \| WRITE` (`CoPhoneGatt.kt:242`) | кубик → телефон, сырой Opus |
| AUDIO_DOWN `…e03` | `…5e03` | `NOTIFY` + CCCD (`:243-244`) | телефон → кубик, сырой Opus |
| TEXT `…e04` | `…5e04` | `WRITE \| WRITE_NO_RESPONSE \| NOTIFY` + CCCD (`:245-246`) | оба, JSON в `[len LE16]` |
| CTRL `…e05` | `…5e05` | `WRITE \| WRITE_NO_RESPONSE \| NOTIFY` + CCCD (`:247-248`) | оба, опкод в `[len LE16]` |

Опкоды (`cophone_ble.cpp:30-36` ≡ `CoPhoneUuids.kt:19-33`):
`LISTEN_START 0x01`, `LISTEN_STOP 0x02`, `ABORT 0x03`, `PING 0x04`, `PONG 0x05`, `STATE 0x06`,
`PAIR_HELLO 0x13`, `PAIR_REPLY 0x14`, `PAIR_ACCEPT 0x15`, `PAIR_REJECT 0x16`, `AUTH_CHAL 0x17`,
`AUTH_RESP 0x18`, `AUTH_OK 0x19`.

Кубик требует наличия всех четырёх характеристик и подписывается на три
(`cophone_ble.cpp:600-613`); при отсутствии любой — `dropClient("no chars")`.

## 3. Фрейминг и MTU

- **TEXT/CTRL**: `[len LE16][payload]`, payload CTRL начинается с опкода; резка по `MTU-3`,
  сборка по адресу отправителя. Телефон: `CoPhoneGatt.kt:51-54` (комментарий), `feed()` `:159-183`,
  `notify()` `:256-288`, `frame()` `:290-296`. Кубик: `framedWrite()` `cophone_ble.cpp:291-316`,
  `feedFramed()` `:333-371`.
- **AUDIO**: один самодостаточный Opus-пакет на write/notify, без префикса длины
  (`cophone_ble.cpp:286-294`, `CoPhoneGatt.kt:270-272`).
- Кубик пишет AUDIO_UP сначала `WRITE_CMD`, при отказе повторяет один раз с ответом
  (`cophone_ble.cpp:405-416`). TEXT/CTRL пишутся всегда с ответом (`:307-313`) — иначе
  характеристика без `WRITE_NO_RESPONSE` молча роняла кадр.
- Буферы сборки на кубике: TEXT 512 Б, CTRL 128 Б, при `want > cap` — resync
  (`cophone_ble.cpp:156-157`, `:345`). Кольца host→loop: CTRL 512 Б, TEXT 1024 Б (`:381-382`).
- **На телефоне лимита на длину сборки нет**: `feed()` пишет в `ByteArrayOutputStream` до
  прихода всего `len` (`CoPhoneGatt.kt:167-181`); префикс допускает 65535 Б.
- MTU: кубик берёт `getMTU()` (по умолчанию 23, минимум 23) — `cophone_ble.cpp:54`, `:607-608`;
  сам MTU не запрашивает, но `connect(peer, true, true, true)` — четвёртый аргумент
  `exchangeMTU` (`cophone_ble.cpp:719`; сигнатура `NimBLE-Arduino 2.5.1`,
  `.pio/libdeps/crowpanel7/NimBLE-Arduino/src/NimBLEClient.h:57`). Явного preferred-MTU в
  `platformio.ini` нет (`grep PREFERRED_MTU` пуст).
- Телефон хранит MTU по MAC (default 23, обновление в `onMtuChanged`) и режет notify до `MTU-3`
  (`CoPhoneGatt.kt:66`, `:79-81`, `:273`).
- Защита от «клиента без подписки»: при записи в AUDIO_UP без активной подписки на AUDIO_DOWN
  телефон рвёт соединение (`CoPhoneGatt.kt:128-138`).

## 4. Discovery: в окне привязки и вне

Кубик (PotsCharm) находит телефон двумя тапами в своём скане:

1. PM2-присутствие с флагом `FLAG_PHONE` (бит `0x02`), nodeId из `md[7..14]` —
   `detection.cpp:362-392`, **под `#if POTS_MESH`**;
2. legacy-адверт с сервис-UUID `…e01` — `detection.cpp:449-462`, под `#if POTS_MESH || POTS_VOICE`.

Кандидат хранится по MAC + nodeId, «свежесть» 30 с, dial-backoff 4 с, перед connect кубик
просит телефон освободить скан (sub 19), ждёт 2.5 с, парковка радио 350 мс
(`cophone_ble.cpp:861-892`, `:660-730`; константы `:107`).

Факты о сборках PotsCharm: во всех env `POTS_MESH=0` (`platformio.ini:177,194,221,232,…`),
значит PM2-тап в прошивку не попадает — остаётся только sighting по UUID `…e01`.

Телефон (Pots) рекламу поднимает **только** из `startPairing()` → `advertisePairing()`
(`CompanionController.kt:207-224`, `:63-75`) и гасит только в `cancelPairing()`
(`:240-245`) и при `setEnabled(false)` (`:194-200`). После успешной привязки (0x15) реклама
**не останавливается** — `stopAdvertising` есть лишь в `cancelPairing`.

Следствия (проверяемые по коду, не решения):

- GATT-сервер живёт всё время, пока `enabled` (`CompanionController.kt:180-183`, `:227-238`);
  флаг `CoPhoneGatt.advertising` означает «сервер запущен», а не «идёт реклама»
  (`CoPhoneGatt.kt:46-47`, `:185`, `:208`).
- Пока пользователь ни разу не нажал «Связать» в этой установке, рекламы нет вообще: кубик
  не увидит телефон. После перезапуска процесса приложения (prefs.enabled=true) реклама тоже
  не поднимается — только сервер (`init` → `setEnabled(true)` → `ensureGatt`).
- Документированный duty-cycle «реклама только в окнах привязки» (`COPHONE-PROTOCOL.md:20-26`,
  `:121`) в коде не реализован: стартовавшая реклама живёт до `cancelPairing`/`forget`/disable.
- В CoPots сейчас **Bluetooth выключен на уровне конфигурации**: `# CONFIG_BT_ENABLED is not
  set` (`sdk/firmware/esp32/sdkconfig.xiaozhi-cube-154:1115`), в `sdkconfig.defaults` платы
  BT-опций нет; `port_ble.cpp` компилируется, но это `PhoneLink` (консоль/OTA), а не CoPhone.
  Скана `…e01` в CoPots нет ни одного.

## 5. Привязка v2 по GATT (байты)

Порядок: `HELLO → REPLY → ACCEPT`, на каждом переподключении `CHAL → RESP → OK`
(`cophone_ble.cpp:429-430`).

| Шаг | Направление | Опкод | Payload (байт) | Кубик | Телефон |
|---|---|---|---|---|---|
| HELLO | кубик → телефон | `0x13` | 40: `ephemPub32 \|\| nodeId8` | `:632-637` | `CompanionController.kt:126-148` |
| REPLY | телефон → кубик | `0x14` | 38: `ephemPub32 \|\| phoneId6` | `:739-779` | `:135-145` |
| ACCEPT (код) | телефон → кубик | `0x15` | 16: `phoneId6 \|\| code6 \|\| hmac4` | `:526-571` | `:247-261` |
| ACCEPT (ack) | кубик → телефон | `0x15` | 6: `phoneId6` | `:569` | `:150-157` (payload не проверяется) |
| REJECT | кубик → телефон | `0x16` | — | не отправляется (только enum) | не обрабатывается |

Ключевое расписание (`CoPhoneCrypto.kt:22-26`, `cophone_ble.cpp:38-42`):

- `pairKey = HKDF-SHA256(shared, salt = nodeId8 || phoneId6, info = "bromesh-cophone-v2", 32)`
  — `CoPhoneCrypto.kt:141-145`, `cophone_ble.cpp:764-767`;
- `SAS = HKDF(pairKey, info="cophone-sas", 4)` BE `mod 1e6` → 6 цифр — `CoPhoneCrypto.kt:148-153`,
  `cophone_ble.cpp:770-776`;
- подтверждение: `HMAC(pairKey, "cophone-confirm" || nodeId8 || phoneId6 || code6)[0:4]`
  — `CoPhoneCrypto.kt:172-182`, проверка `cophone_ble.cpp:547-558`;
- `acceptHmac` (8 Б) в текущем потоке **не используется**: кубик шлёт ack без HMAC, телефон
  payload не читает.

Кубик дополнительно проверяет: `len == 16`, `phoneId` совпадает со своим `s_phoneId`, все 6
символов — цифры (`cophone_ble.cpp:529-540`). Одноразовость: после вывода кода повторный REPLY
игнорируется (`:743`). Таймаут привязки — 120 с (`:1087-1091`). Bond в NVS `cophone2`
(`pk` 32 Б + `pid` 6 Б) — `:259-283`; BLE-адрес не хранится.

На телефоне bond — `SharedPreferences "cophone"`: `pair_key` (64 hex) + `phone_id` (12 hex),
`paired = pairKeyHex.length == 64 && phoneIdHex.length == 12` (`CoPhonePrefs.kt:11-31`).

**Перепривязка (решение CoPots, 2026-11-30).** Открытое окно привязки на кубике — это согласие
владельца, поэтому REPLY с `phoneId`, отличным от забонденного, **принимается**: старый bond
живёт до ACCEPT и заменяется только подтверждённым кодом (брошенный хендшейк его не трогает).
Раньше такой REPLY ронял линк с `stranger's phoneId`, и телефон, переустановивший приложение
(новый `phoneId`, тот же владелец), не мог привязаться вообще — выход был только `forget-key`
по USB. Гейт сессии (`phone_id_ok`) по-прежнему закрыт для чужого `phoneId`: послабление
касается только окна привязки, не живой сессии.

## 6. Аутентификация сессии

| Шаг | Опкод | Payload | Кубик | Телефон |
|---|---|---|---|---|
| CHAL | `0x17` | `nonce16` | `cophone_ble.cpp:646-654` | `CompanionController.kt:159-168` |
| RESP | `0x18` | `hmac16 \|\| phoneNonce16` | проверка `:781-800` | `:162-167` |
| OK | `0x19` | `hmac16` | `:803-809` | `:170-175` (HMAC **не проверяется**) |

- `respKey = HKDF(pairKey, "cophone-resp", 16)`, `hmac = HMAC(respKey, chal16 || phoneNonce16)[:16]`.
- `okKey = HKDF(pairKey, "cophone-ok", 16)`, `hmac = HMAC(okKey, phoneNonce16 || phoneId6)[:16]`.
- Политика кубика: 12 с без ответа → один повторный CHAL, затем разрыв (`:1103-1120`);
  **несовпадение** HMAC дважды → `clearBond()` и разрыв (`:792-800`). Таймаут bond не стирает.
- Аутентификация выполняется на каждом переподключении, но **отдельного гейта «аудио только
  после auth» в приёме нет**: `s_up2` выставляется до CHAL (`cophone_ble.cpp:614-615`), а
  `onDownNotify` кладёт любой пакет в очередь Voice без проверки `s_auth` (`:418-422`), и
  `cpPump` играет очередь без проверки состояния диалога (`voice.cpp:291-345`). Диалог
  открывается только по `s_up2` (`:1016`), то есть ограничение сейчас — поведенческое, не
  криптографическое.

## 7. Opus

| Параметр | Кубик (uplink) | Телефон (uplink→PCM) | Телефон (downlink) | Кубик (downlink) |
|---|---|---|---|---|
| Частота | 16 000 Гц | декодер 48 000 → `decimate3` → 16 000 | 16 000 Гц | декодер на `RATE`=16 000 |
| Кадр | 60 мс = 960 сэмплов | — | 60 мс = 960 сэмплов | `opus_decode(..., 960)` |
| Битрейт | 24 кбит/с, complexity 5, VOICE, WIDEBAND, loss 10 % | — | 24 кбит/с (`KEY_BIT_RATE`) | — |
| Слот пакета | 160 Б (`s_cpQ[64][160]`) | — | фильтр ≤160 Б только для cloud-Ogg | — |

Источники: `voice.h:26-27`, `voice.cpp:46-47`, `:405-417` (энкодер), `:419-421` (декодеры),
`:316` (decode 960), `:64-67` (очередь 64×160), `:519-529` (переполнение — дроп самого старого);
телефон — `CoPhoneOpus.kt:130` (decode 48 кГц), `:170` (`decimate3`), `:232-241`
(encode 16 кГц/960/24 кбит), `CoPhoneDialog.kt:519-520` (фильтр ≤160 для cloud).

Пейсинг downlink — по длительности TOC RFC 6716 (`CoPhoneOpus.kt:115-122`), прайм 180 мс,
перезацеп при опоздании >120 мс (`CoPhoneDialog.kt:453-499`). Синтез — по предложениям
(`:507-529`), очередь ответа ограничена `MAX_FRAMES = 6000` на uplink (`:748`).

Арифметика, важная для контракта: 24 кбит/с × 60 мс = **180 Б** среднего пакета, а слот кубика
— **160 Б**; пакет >160 Б `copPhonePush` молча отбрасывает (`voice.cpp:519-521`). Фильтр ≤160
на телефоне стоит только на cloud-пути; системный TTS-путь размер не ограничивает.

## 8. Диалог: CTRL и JSON

CTRL (кубик → телефон): `LISTEN_START` — начало реплики по VAD (`cophone_ble.cpp:1172`),
`LISTEN_STOP` — конец по тишине/лимиту (`:1196`), `ABORT` — прерывание и закрытие диалога
(`:1034-1037`, `:1048-1062`). Телефон: `CoPhoneDialog.kt:176-183` → `startDialog/stopDialog/abortSpeech`.

CTRL (телефон → кубик): `PONG` на `PING` (`cophone_ble.cpp:815`, `CompanionController.kt:117-118`).
`STATE 0x06` не используется ни одной стороной (grep по `OP_STATE` — только объявление).
`PING` никто не отправляет: обработчик есть, инициатора нет.

JSON кубик → телефон (TEXT): `{"type":"dialog"}` (`cophone_ble.cpp:1018`), `{"type":"text","text":…}`
(`ui_cophone.cpp:358`), `{"type":"sessions"}` (`:381`, `:1164`), `{"type":"session","id":…}`
(`:356`), `{"type":"session_new"}` (`:373`), `{"type":"set","tts":0|1}` (`:369`),
`{"type":"imgtest"}` (`:384`). Приёмник: `CoPhoneDialog.kt:135-174`; неизвестный тип — `else -> Unit`.

JSON телефон → кубик (TEXT): `look` (поза/костюм, `CoPhoneDialog.kt:108-118`), `history`
(`:578-596`), `sessions` (`:533-563`), `state:"listen"` (`:210`, `:267`), `stt` (`:621-625`),
`filler` (`:627-629`), `tts:start|sentence_start|stop` (`:631-647`). Приёмник —
`ui_cophone.cpp:937-1106`; ключи ищутся `strstr`, буферы `text[90]`, `emo[24]`, `kind[12]`
(`:940`). Ветки: `img` `:1009-1036`, `llm` `:1037-1043`, `filler` `:1044-1056`,
`stt` `:1057-1066`, `tts` `:1067-1096`, `state` `:1097-1105`. Любой неизвестный тип с непустым
`"text"` попадает в бабл ассистента (`:1106`).

### `tool` — чем занят агент (CoPots)

`{"type":"tool","name":"web_search"}` — телефон шлёт один раз перед запуском каждого
инструмента (`Platform.sendCompanionTool` → `CoPhoneDialog.pushTool`). Кубик переводит имя
в один из рабочих пулов (`App::work_kind_for`, `core/src/app.cpp`) и персонаж мимирует
задачу, пока не придёт ответ. Ничего не озвучивается и в бабл не попадает: это подсказка
анимации, а не сообщение. Неизвестное имя → пул `THINK`. Снимается на `turn_end`, на первом
`reply`/`reply_delta` и по 20-секундному пределу. Каталог пулов — `animations.md`.

`filler` дополнительно читается тем же словарём: «Ищу в интернете…» даёт пул `WEB`,
«Думаю…» — `THINK`. Хосту, который не умеет слать `tool`, достаточно текста.

## 9. Reconnect, таймауты, поколения

- Кубик: `onDisconnect` сбрасывает диалог/Voice, `s_nextDial = now + 4000`
  (`cophone_ble.cpp:443-455`); dial только при живом кандидате (≤30 с) (`:663`), connect-таймаут
  7 с (`:593`), conn-параметры 12–24 (15–30 мс), supervision 4 с (`:644-645`).
- Телефон: сам не дозванивается (он server). `onConnected` ставит статус `Pairing` **всегда**,
  в том числе для связанного кубика (`CompanionController.kt:77-88`), `Available` — только после
  `0x19` (`:170-175`); `onDisconnected` снимает `connected` (`:90-96`).
- Поколения ответа: `audioGen` инкрементится на прерывание/новый синтез, старые циклы выходят
  (`CoPhoneDialog.kt:241-256`, `:385-400`, `:453-478`); `MAX_FRAMES` — предел uplink-буфера.
- `forget()` на телефоне стирает bond и останавливает сервер (`CompanionController.kt:263-268`,
  `CoPhonePrefs.kt:127-145`); на кубике `forget()` стирает NVS и рвёт линк
  (`cophone_ble.cpp:830-834`).

## 10. Признак нового клиента

В текущем коде **отсутствует**: ни в Pots, ни в PotsCharm нет ни флага «CoPots», ни версии
клиента в HELLO/CTRL (`grep -ri copots` по `apps/pots` — пусто; в `cophone_ble.cpp` — пусто).
Различить «новый клиент» от legacy сейчас можно только косвенно:

- по факту подписки CCCD: запись AUDIO_UP без подписки на AUDIO_DOWN → разрыв
  (`CoPhoneGatt.kt:128-138`);
- по локальным prefs телефона (`pairing`, `awaitCode`, `paired`) — это состояние телефона, а не
  свойство клиента (`CoPhonePrefs.kt:70-94`).

Любое расширение провода, по спецификации, обязано согласовываться по возможностям и не менять
семантику PotsCharm (`docs/superpowers/specs/2026-11-27-copots-design.md:23`); поля для такого
согласования в текущих байтах нет.

## 11. Отсечение неподдерживаемых возможностей (факты)

- Телефон реализует: `dialog/wake`, `session_new`, `sessions`, `session`, `set`, `text`, `stt`,
  `tts`, `filler`, `look`, `history`, `state`. Не реализует: `imgtest` (уходит в `else -> Unit`),
  `img`, `alert`, `widget`, синхронизацию персонажа сверх `look`.
- Кубик (PotsCharm) умеет рисовать `img` (чанки base64, `ui_cophone.cpp:1009-1036`) и `llm`
  (`:1037-1043`) — Pots их не отправляет.
- `emotePose()` (`ui_cophone.cpp:904-935`) сопоставляет эмоцию с позой, но **не применяет её**:
  в цикле стоит `if (strstr(low, e.n)) { return; }` без вызова Potsy. То есть `llm.emotion` и
  `filler.emotion` сейчас не дают видимой реакции.
- Спецификация относит персонажа, костюмы, фоны и кнопки к устройству
  (`docs/superpowers/specs/2026-11-27-copots-design.md:7`, `:25`); в проводе для них есть только
  `look` (7 числовых полей) и `history`.

## 12. Граница HerPots/CoPots (что именно заменяется)

- Граница транспорта: `hg::Transport{connect, send_text, send_binary, close}` —
  `CoPots/sdk/firmware/core/include/hg/hal.hpp:111-120`; в сборке сейчас `hgp::WsTransport`
  (`esp32/main/main.cpp:53`).
- События записи: `App::start_listening` (`core/src/app.cpp:2155`), `finish_listening` (`:2209`),
  `send_mic_frame` (`:2200-2207`), `send_audio_start` (`:2305-2320`, поля `rate`/`format:"pcm16"`),
  `pump_recording` (`:2321`); лимит реплики `kMaxUtteranceMs = 60000` (`core/include/hg/app.hpp:295`),
  кадр `kMicFrameMs = 40` (`app.cpp:91`), `mic_rate = 16000` (`app.hpp:45`).
- Провод HerPots: JSON `audio.start`/`audio.end`/`audio.cancel` + бинарные PCM16-кадры с
  4-байтовым заголовком (`core/include/hg/protocol.hpp:23`, `app.cpp:2203`, `:2327`), 40 мс.
  Провод CoPhone: CTRL-опкоды + сырой Opus 60 мс без заголовка. Соответствие событий —
  предмет D3, здесь только зафиксировано, что это **разные** провод и разный формат кадра.
- `esp32/main/port_audio.cpp` — только I2S (микрофон/динамик), ни Opus, ни провода:
  `port_audio.cpp:1-20`, `:86-114` (mic), `:171-190` (speaker). Opus-декодер — отдельный
  `esp32/main/port_opus.cpp:19-45` (`opus_decoder_init` на частоте динамика). Ссылка плана D1 на
  `esp32/main/port_audio.cpp` как на участника байтового контракта — неточна; байты Opus
  определяются `voice.cpp` (PotsCharm) / `port_opus.cpp` (CoPots).
- `port_ble.cpp` в CoPots — `PhoneLink` (консоль/OTA через NimBLE), к CoPhone не относится:
  `port_ble.cpp:1-3`, `port.hpp` (`PhoneLink`).

## 13. Происхождение и лицензии

| Код | Происхождение | Лицензия (факт на диске) | Совместимость |
|---|---|---|---|
| `PotsCharm/src/cophone_ble.cpp` | PotSquad `src/cophone_ble.cpp` (baseline-копия `3a233be`, 2026-10-28; 13 коммитов CoPhone-работы `teletonn`), в репо лежит и копия-референс `references/potsquad-src/cophone_ble.cpp` | GPL-3.0 (`PotsCharm/LICENSE`); PotSquad — GPL-3.0 (`docs/REUSE-MAP.md:10`) | В CoPots (GPL-3.0, `CoPots/LICENSE`) перенос допустим |
| `apps/pots/.../cophone/*.kt` | PixelTag-App `android/.../cophone/` (`CoPhoneDialog.kt:21-23`: «Adapted from the PixelTag CoPhoneBridge audio core (Apache-2.0)»); `CoPhoneUuids.kt` совпадает с PixelTag побайтово, кроме `package` | Pots — Apache-2.0 (`apps/pots/LICENSE.txt`). **В `PixelTag-App` файла LICENSE/COPYING/NOTICE на диске нет** (`find` пуст), заявленная Apache-2.0 подтверждается только `docs/REUSE-MAP.md:11` | Перенос GPL-кода PotsCharm в Pots (Apache-2.0) несовместим; обратный перенос допустим |
| `CoPots/...` | HerPots `749f355d` (дерево `b354de15…`), импорт `e15d72b` | GPL-3.0 + MIT-части SDK (`CoPots/NOTICE.md`) | — |

Не проверено (нет на диске): комментарий `CoPhoneUuids.kt:7` о «байт-в-байт с
`firmwares/voice/pixeltag/main/display/compixi/cophone.cc`» — файла нет ни в одном локальном
репозитории (`find /run/media/al/ARCHIVE/code -iname '*cophone*'` по compixi пуст). Утверждение
о байтовой идентичности с этим файлом остаётся неподтверждённым; подтверждена идентичность
Pots ↔ PixelTag-App и совпадение констант с PotsCharm.

## 14. Проверяемые отличия

Нумерация — для ссылок в отчётах D2–D5. Каждое отличие воспроизводится командой из §0 или
чтением указанных строк.

| № | Отличие | Где | Значение |
|---|---|---|---|
| D-1 | Частота downlink | `COPHONE-PROTOCOL.md:81` («downlink Opus 24 кГц») и комментарий `voice.cpp:516` («phone TTS @24kHz») против `voice.h:26-27` + `CoPhoneOpus.kt:232-241` | Фактически 16 кГц обе стороны; документ и комментарий устарели |
| D-2 | Payload HELLO | `CoPhoneUuids.kt:27` и `COPHONE-PROTOCOL.md:36` («[ephem 32][cubeMac 6]») против `cophone_ble.cpp:632-637` (40 Б: ephem32+nodeId8) | Комментарий/док неверны; телефон читает 8 Б nodeId (`CompanionController.kt:128`) |
| D-3 | `CP_PAIR_ACCEPT 0x15` | `CoPhoneUuids.kt:29` («[hmac 8]») против `CompanionController.kt:255-258` (16 Б `phoneId6+code6+hmac4`) и `cophone_ble.cpp:569` (6 Б ack) | Один опкод, три разных payload в двух направлениях |
| D-4 | Проверка `AUTH_OK` | PixelTag `CoPhoneBridge.kt:712-725` проверяет HMAC(okKey) против `CompanionController.kt:170-175` (не проверяет) | Телефон Pots принимает любой `0x19` |
| D-5 | Код привязки в логах | `CompanionController.kt:252-254` печатает `code=` и `hmac=` в logcat | Нарушает ограничение плана «никаких кодов и ключей в логах» (`docs/superpowers/plans/2026-11-27-copots-ble-dialog.md:17`) |
| D-6 | Реклама вне привязки | `CompanionController.kt:207-224` (старт только из `startPairing`) и `:240-245` (стоп только в `cancelPairing`); `COPHONE-PROTOCOL.md:121` обещает duty-cycle | Реклама не гасится после привязки и не поднимается после рестарта процесса; duty-cycle не реализован |
| D-7 | Смысл флага `advertising` | `CoPhoneGatt.kt:46-47`, `:185`, `:208` | Означает «GATT-сервер запущен», не «идёт реклама» |
| D-8 | MTU | `COPHONE-PROTOCOL.md:180` («MTU ≥183») против отсутствия preferred-MTU (`platformio.ini`) и `notify()` без префикса для AUDIO_DOWN (`CoPhoneGatt.kt:270-288`) | При MTU 23 пакет >20 Б режется на несколько notify, а кубик считает каждый notify отдельным Opus-пакетом (`cophone_ble.cpp:418-422`) — контракт требует MTU ≥ max(packet)+3 |
| D-9 | Размер пакета downlink | 24 кбит/с × 60 мс ≈ 180 Б (`CoPhoneOpus.kt:233,241`) против слота 160 Б (`voice.cpp:64-66,519-521`) | Пакеты >160 Б отбрасываются на кубике; фильтр ≤160 есть только на cloud-пути (`CoPhoneDialog.kt:520`) |
| D-10 | Комментарий очереди | `voice.cpp:64` («~1.3 s at 20 ms packets») при кадрах 60 мс (`voice.h:27`) | Реальная глубина 64×60 мс ≈ 3.8 с |
| D-11 | VAD-лимиты | `cophone_ble.cpp:148` (тишина 720 мс), `:153` (30 с) против `COPHONE-PROTOCOL.md:83` (700 мс, 12 с) | Документ устарел |
| D-12 | Таймаут привязки | `cophone_ble.cpp:1087-1091` (120 с) против `COPHONE-PROTOCOL.md:176` (20 с) | — |
| D-13 | Мёртвые опкоды | `PING 0x04` (нет отправителя), `STATE 0x06` (нет обработчика), `PAIR_REJECT 0x16` (не отправляется) | `cophone_ble.cpp:815`, `CoPhoneUuids.kt:22-30` |
| D-14 | Статус при подключении | `CompanionController.kt:86` ставит `Pairing` даже для связанного кубика | UI показывает привязку до `0x19` |
| D-15 | Проверка HELLO | телефон принимает `0x13` без проверки `prefs.pairing`/инвайта (`CompanionController.kt:126-133`); кубик проверяет свой `s_pairing` (`cophone_ble.cpp:735-739`) | Асимметрия проверок |
| D-16 | Лимит сборки на телефоне | `CoPhoneGatt.kt:167-181` без верхней границы; кубик ограничен 512/128 Б (`cophone_ble.cpp:156-157`) | Потенциальный рост памяти на телефоне при мусорном префиксе |
| D-17 | `emotePose` не применяет позу | `ui_cophone.cpp:904-935` | Эмоции `llm`/`filler` не видны на персонаже |
| D-18 | Точка Opus в плане D1 | план ссылается на `esp32/main/port_audio.cpp`, но там только I2S (`port_audio.cpp:1-20`) | Байты Opus — `voice.cpp`/`port_opus.cpp` |
| D-19 | BT в CoPots выключен | `sdkconfig.xiaozhi-cube-154:1115` (`# CONFIG_BT_ENABLED is not set`) | Для D2 нужно включение NimBLE в конфигурации платы |
| D-20 | Признак клиента | §10 | Поля нет; расширение потребует согласования по возможностям |
| D-21 | Нет гейта «аудио после auth» | `cophone_ble.cpp:614-615` (`s_up2` до CHAL), `:418-422` (приём без проверки `s_auth`), `voice.cpp:291-345` (воспроизведение без проверки диалога) | Review Focus №1 плана («GATT … с непройденной проверкой не получает аудио») текущим кодом не обеспечен |
| D-22 | Противоречие о длине кадра | `voice.h:27` и `CoPhoneOpus.kt:241` (60 мс) против комментария `voice.cpp:319-322` («MediaCodec Opus encoder emits 20 ms packets») | Нужно измерение; от длины кадра зависят слот 160 Б и глубина очереди |

## 15. Что осталось непроверенным (нужно железо)

- Фактический согласованный MTU на паре Android + ESP32-S3 (влияет на D-8) и реальные размеры
  Opus-пакетов системного TTS (D-9).
- Поведение рекламы Android после `startPairing` при сворачивании/doze и после рестарта
  процесса (D-6) — по коду видно только отсутствие вызовов, поведение ОС не проверялось.
- Пропускная способность линка при 60 мс-кадрах и очереди 64 слота (D-10) — только измерением.
- Кто именно (кубик или телефон) первым отваливается по supervision 4 с при потере связи.

## 16. Вопросы ведущему (не решения)

1. Расширять ли провод признаком клиента/возможностей (§10) или различать CoPots по поведению
   (D2 требует «legacy клиенту не назначать режим CoPots автоматически»).
2. Достаточно ли 16 кГц/60 мс для downlink в CoPots или нужен отдельный формат (D-1, D-9).
3. Чинить ли D-5 (код в логах) в рамках D2 или отдельной задачей Pots.
4. Нужен ли `capabilities.md` (третий пункт D1) отдельной карточкой — в этой задаче он не
   создавался.

## 17. CoPots: что добавлено к проводу в этой поставке

Раздел описывает кадры, которых в сверке §1–§15 нет: их добавил CoPots, и обе стороны понимают их
штатным разбором приложения (тип сообщения, а не новый бинарный формат). Legacy CoPhone их не
отправляет и не получает.

| Кадр | Направление | Кто отправляет | Кто обрабатывает |
|---|---|---|---|
| `{"type":"prompt","id","title","text","ttl_s"}` | телефон → кубик | `CopotsConfirmRelay.onPending` | `App::h_prompt` (штатный экран вопроса) |
| `{"type":"prompt.close","id"}` | телефон → кубик | там же, когда запрос снят/истёк/отвечен на телефоне | `App::h_prompt_close` |
| `{"type":"prompt.reply","id","answer":"yes"\|"no"}` | кубик → телефон | `App::answer_prompt` | `CoPhoneDialog.onTextUp` → `respondMcpConfirmation` |
| `{"type":"notice","text","ttl_s"}` | телефон → кубик | `CoPhoneDialog.sendStatus` (отказ движка STT, пустое распознавание, ошибка декодирования) | `App::h_notice` (строка статуса на любом экране; `status` виден только на экране «думаю») |
| `{"type":"ambient","on":true\|false}` | телефон → кубик | Pots (сеанс фоновой записи) | `App::h_ambient` |

Ограничения, важные для обеих сторон:

- TEXT-буфер сборки кубика — 512 байт (`Framer::kTextCap`); кадр длиннее отбрасывается целиком.
  Телефон держит кадр подтверждения в пределах 480 байт и обрезает текст по границам символов.
- Все пять кадров идут под тем же гейтом, что и диалог: на незащищённом линке не проходят ни в одну
  сторону (мост режет inbound/outbound TEXT).
- `ttl_s` подтверждения равен окну гейта Pots (120 с); после него ответ ничего не подтверждает.
- Идентификаторы подтверждения — id запроса гейта (UUID), не позиции и не заголовки.

Движок распознавания речи провод не выбирает: его читает приложение из собственных настроек
(`getSttEngine()`), см. `stt-engine.md`. Подробности подтверждений — `confirmations.md`, фоновой
записи — `ambient-capture.md`, порядок прогона на стенде — `bench-runbook.md`.

## 18. Кубик: сессии и кнопки (реализация, CoPots)

Реализация раздела «Активная сессия и кнопки кубика» из `docs/copots/dialog-controls.md`.
Кубик хранит только снимок последнего ответа `sessions`; ID чата на кубике нет — телефон
хранит и восстанавливает текущий чат сам.

| Действие кубика | Путь |
|---|---|
| Короткий `VOL+` на Ready | `{"type":"sessions"}` — штатное поведение кнопки сохранено (список, не сброс); `app.cpp` (`open_sessions_list`) |
| Долгий `VOL+` (2 с) из Ready | один `{"type":"session_new"}`; без записи, без запроса агенту, без хода (`copots_session_new`); повторно за одно удержание не уходит |
| Выбор из списка | `{"type":"session","id":"…"}` — токен из текущего снимка (`session_select`); идентификаторы — короткие индексы снимка (`CoPhoneDialog.kt sendSessions`), между снимками не сравниваются и не смешиваются |
| Разрыв связи | снимок сбрасывается (`drop_session`); выбор по устаревшему снимку невозможен |

Подтверждения (граница протокола, APK не менялся):

- **Переключение** подтверждается только приходом `history` (штатный `switchSession` →
  `loadConversation` → `sendHistory`): до `history` PTT на кубике заблокирован, повторная
  команда не отправляется ни автоматически, ни по таймауту (10 с → подсказка
  «Нет подтверждения», результат показывается как неопределённый). Ожидание снимают ровно
  три события: `history`, долгий `VOL+` (новый чат делает старое переключение
  несущественным — `session_new` не сбрасывает телефон, поэтому после него кубик ничего
  не заявляет) и разрыв связи. Свежий ответ `sessions` ожидание не снимает.
- **Переоткрытие списка** гасит снимок: старые строки остаются на экране для просмотра,
  выбор блокируется до свежего ответа `sessions` — телефон к моменту доставки ответа мог
  пересобрать индексы снимка, и пик по старым токенам попал бы в чужой чат.
- **Создание нового чата** подтверждения в штатном проводе не имеет: `session_new`
  отвечает только `state:"listen"` от `startDialog()`, а новый пустой чат в `sessions`
  не появляется (не сохранён). Кубик показывает «Запрошен новый чат» и не заявляет
  успеха — подтверждение создания остаётся разрывом протокола, зафиксированным здесь.
- `active:""` в ответе означает «активного нет в списке», а не подтверждение создания.
- После подтверждения кубик сам запрашивает `{"type":"sessions"}` — актуальную отметку
  активного чата даёт только телефон.

Хост-гейт: `hg_copots_tests` — 8 новых кейсов на реальные TEXT-команды (запрос списка,
токен снимка, подтверждение `history`, один `session_new` за удержание, запрет сброса на
двух PTT и reconnect, запрет выбора после разрыва, иммунитет снимка при незавершённом
выборе); PIO-таргеты `xiaozhi-cube-154` и `esp32s3-breadboard`.
