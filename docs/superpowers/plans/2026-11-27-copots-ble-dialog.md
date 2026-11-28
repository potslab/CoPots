# CoPots BLE Dialog Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Голосовой диалог с агентом Pots через BLE на xiaozhi-cube-154, с интерфейсом HerPots.

**Architecture:** CoPots адаптирует границу `hg::Transport` к существующему CoPhone, а Android использует текущие настройки Companion, агентный чат и выбранный STT. Протокольные различия CoPots явно определяются до включения новых действий и не меняют legacy CoPhone по умолчанию.

**Tech Stack:** ESP-IDF/NimBLE, PlatformIO, C++, Opus, Kotlin/Compose, Android BLE.

**Spec:** [CoPots §1–2, §4–5](../specs/2026-11-27-copots-design.md).

**Обязательное дополнение D2–D5:** [управление диалогом с кубика](../../copots/dialog-controls.md), включая критерии приёмки профилей, последних 8 сессий, нового чата и подтверждений.

## Global Constraints

- Android + `xiaozhi-cube-154` сначала; на кубике ни Wi-Fi, ни зависимости от Hermes-плагина в рабочем сценарии.
- UI и локальные настройки HerPots сохраняются; ложных статусов нет. Вход в Pots только через Настройки → Companion.
- Аудио только с аутентифицированным контрагентом по конфиденциальному каналу. Никаких кодов привязки, ключей, аудио и текста в логах.
- Ветка Pots из `5e3b9ee6` или согласованного актуального main; работы и тесты в отдельных worktree, публикация через ведущего. Не изменять HerPots, PotsCharm, PotsWatch.
- До ревью плана карты реализации заблокированы. Перед изменениями: red → green, один набор Gradle и одна сборка PIO одновременно. Не устанавливать пакеты без разрешения владельца.

## Review Focus

1. GATT со старым MAC и непройденной проверкой не получает аудио: D2, тест пары/линка.
2. Задержанный хвост аудио не обгоняется STOP: D3, тест порядка.
3. Обрыв с отложенным STT не создаёт ход: D4, тест поколения.
4. Внешний источник не поддерживается системным STT: D4, тест нулевых вызовов других движков.
5. Смена чата и ответы другого диалога не меняют ответ кубика: D4, тест привязки к ходу.

---

### D1. Базовая сборка и карта переноса (pifiya + tesla; решение остаётся у ведущего)

- [ ] Проверить дерево `git rev-parse e15d72b^{tree}` (`b354de153e91197fa113bb540bbb8588081291b3`) и собрать базу в отдельном рабочем дереве, корень `sdk/firmware/esp32`: `pio run -e xiaozhi-cube-154`. Сохранить лог, exit code, `sha256sum` образа, RAM/Flash/размер раздела. Хост: `cmake -S sdk/firmware -B "$TMPDIR/copots-baseline-host"` и `cmake --build "$TMPDIR/copots-baseline-host" --target hg_core_tests`, затем запустить `hg_core_tests` из каталога сборки. Не записывать на устройство.
- [ ] В `docs/copots/wire-contract.md` сопоставить bytes производителя и потребителя: `PotsCharm/src/cophone_ble.cpp`, Pots `CompanionController.kt`, `CoPhoneGatt.kt`, `CoPhoneUuids.kt`, HerPots `core/src/app.cpp:2155–2345`, `esp32/main/port_audio.cpp`. Включить discovery во время и вне привязки, порядок авторизации и отправки, формат Opus, ограничения MTU, признак нового клиента, правила reconnect и отсечение неподдерживаемых возможностей. Проверить происхождение/лицензию кода прежде чем копировать реализацию. KMP-файлы далее указаны относительно `composeApp/src/<sourceSet>/kotlin/com/pusios/pots/`.
- [ ] В `docs/copots/capabilities.md` указать для каждой существующей команды HerPots: источник, штатный аналог Pots либо честный недоступный статус. Персонаж, пользовательский костюм, фоны и настройка кнопок принадлежат устройству; синхронизация не должна их перетирать. Ведущий утверждает обе карты до D2–D4; зафиксировать их отдельным коммитом.

### D2. Пара и транспорт (tesla / kodi, разные деревья)

**Files:** CoPots создать `sdk/firmware/esp32/main/port_cophone.cpp`; изменить `sdk/firmware/esp32/main/{main.cpp,CMakeLists.txt}` и `sdk/firmware/esp32/boards/xiaozhi-cube-154/sdkconfig.defaults`. Pots изменить `androidMain/companion/CompanionController.kt` и `androidMain/companion/cophone/CoPhoneGatt.kt`. Контракт приложения/кубика из D1 обязателен.

- [ ] Тест входов: `untrusted→AUDIO_UP` → 0 доставок; `trusted, unencrypted→AUDIO_UP` → 0 доставок для CoPots; `trusted, encrypted, current epoch→AUDIO_UP` → 1; старое поколение и старый MAC отдельно → 0. Сохранить результат до правок. Тест забывания: `forget` сбрасывает ключ, контекст и активный линк; старое сообщение после `forget` отклоняется.
- [ ] Реализовать GATT client на ESP-IDF с существующим discovery и контроллером Pots. `hg::Transport::connect`, `send_text`, `send_binary`, `close` остаются границей существующего `App`. Реальные `on_transport_*` вызываются из прикладного потока. Проверку авторизации/шифрования вынести до доступа к диалогу; переподключение опирается на стабильный ID и ограниченный backoff. Проверить подписку, длины, отмену и очистку очередей на смене поколения. На телефоне подтверждение кода не выдаёт успех при неотправленном notify; legacy клиенту не назначать режим CoPots автоматически.
- [ ] Повторить тесты, хост-компиляцию и `pio run -e xiaozhi-cube-154`. Зафиксировать отдельные коммиты после ревью.

### D3. Путь кнопка → аудио (tesla; ведущий принимает UX)

**Files:** `sdk/firmware/core/src/app.cpp` (начало/конец записи), `sdk/firmware/esp32/main/port_cophone.cpp`, `sdk/firmware/core/CMakeLists.txt` и `sdk/firmware/tests/test_copots_ptt.cpp`.

- [ ] Тест mock-транспорта: нажатие/тишина/пакеты `[one, two]`/отпускание/повтор отпускания → `[START, one, two, STOP]`; незавершённая очередь → STOP не передан; обрыв до STOP → отмена. Запустить и сохранить red. Граница: `send_text` и `send_binary` возвращают успешный приём очередью, а не доставку; результат перевода `audio.end` зависит от успешной отправки хвоста.
- [ ] Перевести события HerPots `audio.start`/`audio.end`/отмену в CoPhone CTRL и аппаратный Opus-путь в BLE AUDIO. Не разрезать кадр Opus и не выдавать отказ транспорта за удачную запись. Воспроизводить ответ через существующий I2S тракт; bubble показывает текст. Реализовать честный offline/pairing и текущую визуальную тему, не переносить палитру или экран из PotsCharm.
- [ ] Повторить red-набор, сравнить baseline и новую сборку, проверить неиспользование WS/провиженирования для целевого профиля. Коммит после ревью.

### D4. STT и ход чата (kodi; ведущий принимает UX)

**Files:** `androidMain/companion/cophone/{CoPhoneDialog,CoPhoneAsr,CoPhoneOpus}.kt`; `androidMain/handsfree/AndroidSpeechToText.kt` только если выбранный нативный сервис действительно поддерживает внешний источник; `commonMain/data/{DataRepository,RemoteDataRepository}.kt` только если штатный результат невозможно связать с ходом иначе; `commonMain/ui/settings/CompanionSettingsSection.kt` только текст инструкций и реальные статусы. Тесты чистой логики в `commonTest/companion/CopotsTurnTest.kt`.

- [ ] Тестовый контракт поведения: `start(g=1, chat=A, selected=Vosk) → audio → stop → stop` вызывает один offline recognizer и один ход A; после `disconnect(g=1) → STT callback(g=1)` хода нет. `System(externalAudioUnsupported)` отдаёт конкретную ошибку, 0 вызовов облака, 0 открытий встроенного микрофона. Ответ из чата B не используется для хода A. Неуспех распознавания и пустой текст дают 0 вызовов `ask`. Повторить для legacy без CoPots-признака: старый протокол продолжает работать.
- [ ] Разделить жизненные циклы PTT и legacy VAD: только START открывает окно PTT, STOP закрывает его; отмена инвалидирует STT, запрос и вывод. В момент START брать текущие `DataRepository.getSttEngine()` и модель/параметры настроек. Vosk получает PCM с кубика; `System` получает именно внешний источник на поддерживаемой связке проверенного Android/провайдера или честную ошибку; иной движок — только если он есть в пользовательских настройках и поддерживает этот поток. Не брать результат из глобального `lastRenderedAssistant()` без связи с ходом. Использовать связанный ID запроса/сообщения, существующий TTS/Opus и политику настроек.
- [ ] `./gradlew --no-daemon --no-parallel --max-workers=1 spotlessApply :composeApp:desktopTest :androidApp:assembleFossDebug`; для изменений UI/строк также `:screenshotTests:compileDebugUnitTestKotlin`. Сохранить результаты XML, exit code и хеш APK. Коммит в Pots после ревью, интегрирует ведущий.

### D5. Совместная приёмка (linus + ведущий)

- [ ] Проверить точные SHA и diff, сборку ELF/образа, отсутствие аппаратных заглушек, размеры относительно D1. Опубликовать CoPots только в приватный `pusi-os/copots`: `gh repo view pusi-os/copots --json visibility,url`, любое несовпадение приватности блокирует push. Не выгружать локальные логи, аудиофикстуры с частными разговорами, конфиги и ключи.
- [ ] Сообщить владельцу, когда QA-проверенный образ готов; после подключения USB подтвердить порт, записать прошивку и сохранить загрузочный лог. На реальном телефоне: «Связать», неверный/верный код, русская фраза, ответ и TTS, отмена, отказ разрешения, разъединение/возврат без повторного запроса и без Hermes/Wi-Fi. Прогнать legacy PotsCharm. Сверить локальный STT с отключённой сетью и дополнительно проверить выбранные поддерживаемые провайдеры по разрешению владельца.
- [ ] `docs/copots/ble-acceptance.md`: SHA прошивки, версия установленного Pots, хеш бинарника, тесты, логи, список пройденных сценариев и ограничения. Первый тест на железе проверяет PTT-диалог с агентом через Pots. HerPots для Hermes прошивается отдельно и вне сценария приёмки CoPots. Закрытие D5 разблокирует фон.
