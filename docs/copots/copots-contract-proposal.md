# CoPots: предложение общего wire-контракта (кубик ↔ телефон)

Статус: проект для обсуждения с ведущим (задача t_086957fe, D2–D3). Не утверждено —
до согласования голосовой режим в продукте не включается (комментарий ведущего,
2026-11-27). База: `docs/copots/wire-contract.md` (проверено ревью D1) и
`docs/copots/capabilities.md` (решения D1). Реализация моста: `hg::copots::PttBridge`
(`sdk/firmware/core/{include/hg,src}/copots.*`), тесты: `sdk/firmware/tests/test_copots_ptt.cpp`.

## 1. Идентификаторы (без изменений, CoPhone v2)

Как в wire-contract.md §2 — три существующие реализации совпадают, ничего нового не вводим:

- SERVICE `8f4b8c1e-9d2a-4c5e-b6f0-1a2b3c4d5e01`
- AUDIO_UP `…5e02` (кубик → телефон, сырой Opus, WRITE_NO_RESPONSE|WRITE)
- AUDIO_DOWN `…5e03` (телефон → кубик, сырой Opus, NOTIFY+CCCD)
- TEXT `…5e04`, CTRL `…5e05` (оба направления, JSON/опкод в `[len LE16]`)
- legacy-адверт сервис-UUID `…e01` — discovery кубика не ломается.

CTRL-опкоды: `LISTEN_START 0x01`, `LISTEN_STOP 0x02`, `ABORT 0x03`, `PING 0x04`,
`PONG 0x05`, `STATE 0x06`; pairing/auth `0x13…0x19` (портом, не мостом).

Новое для CoPots-режима — только содержимое TEXT (см. §6), новых UUID/опкодов/полей
протокола не требуется.

## 2. Защита (гейт, без эвристик)

Гейт открыт ⟺ все пять условий; иначе мост не пропускает ни байта диалога в обе
стороны (`Gate::link_secure()`, capabilities.md «mutual confirmation, без эвристик»):

1. `bonded` — в NVS кубика сохранён pairKey для этого phoneId;
2. `encrypted` — ENC_CHANGE подтверждил **аутентифицированное** шифрование
   (`sec_state.authenticated`, эталон port_ble.cpp). SMP порт задаёт
   `sm_sc=1, sm_mitm=1, sm_bonding=1` (эталон port_ble.cpp:346-349) — Just Works
   не предлагается, а паринг, закончившийся без аутентификации, рвёт линк
   (голос остаётся закрыт);
3. `authed` — CHAL/RESP/OK этого сеанса прошли;
4. `epoch_current` — обмен прошёл под ТЕКУЩИМ bond'ом. В v2-проводе поля эпохи
   нет: RESP/OK сходятся только под расписанием текущего сохранённого pairKey,
   чья соль связывает (node, phoneId) — это транзитивное доказательство
   актуальности пары; явное поле эпохи — открытый вопрос §9.5;
5. `phone_id_ok` — phoneId, вшитый в соль pairKey, доказан транзитивно (RESP
   над bonded pairKey). Явно phoneId сверяется при pairing: ACCEPT обязан
   нести phoneId из REPLY (`pair_check_accept`), а pairing другого телефона
   при живом bond рвёт линк, bond сохраняется. Явное объявление phoneId при
   reconnect — открытый вопрос §9.6.

- App не видит transport, пока порт не вызвал `on_link_open()` на открытом гейте:
  на экране кубика нет признаков связи до реальной защищённой сессии.
- События чужого поколения линка (conn-handle уже сброшенной ноги) игнорируются:
  ни события состояния, ни трафик мёртвой ноги не действуют на текущую и не
  открывают гейт.
- MAC/CCCD/тайминги — НЕ признаки доступа (capabilities.md).
- `forget()` гасит все пять условий; порт после вызова чистит свой NVS-bond.
- Голосовой режим не включается в продукте до утверждения контракта (правило ведущего).

## 3. Discovery / reconnect

- Discovery: кубик — GATT client (central), телефон — peripheral, как в CoPhone v2;
  legacy-адверт `…e01` сохраняется для sighting.
- Reconnect: переподключение только к привязанному phoneId; на каждом link`e заново
  CHAL/RESP/OK (`authed` — per-session). Не-текущая эпоха или чужой phoneId = гейт
  закрыт, без fallback в legacy.
- Разрыв link'а посреди utterance: мост сбрасывает utterance-состояние и сообщает
  App (`on_transport_closed`); в провод для мёртвого utterance не пишется ничего
  (тест «the link dropping mid-utterance cancels it»).
- Отказ очереди (write вернул отказ) в пределах utterance: ни STOP, ни успешный
  хвост — `ABORT`; App после неуспешного `send` перерукопожатывает (hello/auth),
  следующее utterance открывается чисто (тест «a refused tail write means ABORT»).
- Отказ самого STOP после ушедшего хвоста — тоже отмена: `ABORT`, а не
  полусентийный STOP (телефон, получивший аудио без конца, ждал бы вечно; тест
  «a STOP refused after the tail means ABORT»).
- Смена поколения линка на последнем чанке до STOP: STOP мёртвого поколения в
  провод не уходит, App получает `on_transport_closed`, трафик мёртвой ноги
  отбрасывается (тест «a generation change on the last chunk keeps STOP off
  the wire»).

## 4. MTU и фрейминг

- TEXT/CTRL: `[len LE16][payload]`, резка по `MTU-3`, сборка по адресу отправителя —
  как в CoPhone v2 (wire-contract.md §3). Буферы кубика: TEXT 512 Б, CTRL 128 Б,
  при переполнении — resync.
- AUDIO: один самодостаточный Opus-пакет на write/notify, без префикса длины.
- Слот AUDIO: ≤200 Б на пакет (см. §5, arithmetic: 24 kbit/s × 60 мс = 180 Б против
  160 Б слота CoPhone — предложение, требует подтверждения контрактом до
  интеграции (§9.2), см. capabilities.md решение 2; пакет больше 200 Б мост
  отбрасывает как «не наш Opus»).
- MTU: телефон/кубик согласуют штатно (минимум 23); мост MTU не знает и не зависит
  от него — фрейминг порт закрывает. MTU-зависимых решений в контракте нет.

## 5. Аудио (uplink/downlink)

- Обе стороны: mono Opus 16 кГц, кадр 60 мс = 960 сэмплов, пакет ≤200 Б (D1: mono
  Opus 16/60 обе стороны; padding только финального кадра).
- Кубик вверх: App шлёт PCM16 кадры 40 мс (640 сэмплов); мост тилит 3:2 в Opus-кадры
  60 мс (каждые 3 mic-кадра = 2 Opus-кадра), финальный неполный кадр добивается
  тишиной в `audio.end`. 64×60 мс ≈ 3.8 с буфера — арифметика D1, пересчитана ревью.
- Телефон вниз: Opus-пакет ≤200 Б → мост кладёт его в бинарный кадр App-wire
  (`[channel=Audio][stream][seq LE16][packet]`) со своим stream-идентификатором.
- Спека в hello App не добавляет `format:"opus"` на uplink: App-сторона не знает про
  Opus, трансляция — зона моста (герметичный адаптер, решение D1).

## 6. TEXT-трансляция (предложение, требует согласования)

CoPots-режим: телефон говорит App-wire (как Hermes-сервер), мост только
переводит специфичные сообщения и всё, что не его, пропускает дословно:

- App → телефон: `audio.start` → CTRL `LISTEN_START`; `audio.end` → хвост+`LISTEN_STOP`;
  `audio.cancel` → CTRL `ABORT`. Весь остальной JSON App-wire (`hello`, `auth`,
  `session.new`, ответы challenge и т.д.) — TEXT verbatim.
- Телефон → App (предложение):
  - `{"type":"stt","text":…}` → `{"type":"transcript","text":…}`;
  - `{"type":"tts","phase":"start"}` → App `audio.start` (stream кубика), `phase:"stop"`
    → App `audio.end`; прочие фазы (sentence_start) не маршрутизируются;
  - AUDIO-packet'ы сопровождаются этими TEXT-событиями (порядок: TEXT-событие
    открывает поток до первого пакета);
  - всё остальное (в т.ч. `{"type":"reply",…}` — маршрут App `kRoutes`) — verbatim.
- История чатов Companion: предел остаётся «до 8 последних чатов» (решение
  владельца, 2026-11-27; заменяет прежние 10). В wire НЕ добавляется поля лимита и
  список чатов кубика НЕ расширяется — лимит живёт на стороне Companion.

## 7. Порядок PTT (D3, проверено тестами)

Hold ≥350 мс (App сам отменяет более короткие как «too short»):

1. press → App `audio.start` → мост: CTRL `LISTEN_START`, utterance открыта;
2. mic-кадры 40 мс → Opus-пакеты 60 мс по мере накопления (3:2);
3. release → App `audio.end` → мост: padded tail уходит WITH RESPONSE (write-
   with-response; подтверждение телефона — callback статуса 0) и только после
   него CTRL `LISTEN_STOP` — и только если каждый write этой utterance был
   принят. Пустой буфер на release (последний чанк — целый кадр): STOP идёт
   сразу — ATT обрабатывает PDU носителя по порядку, подтверждённый STOP не
   может обогнать необработанный чанк;
4. tap <350 мс → App `audio.cancel` → мост: CTRL `ABORT`, аудио не было;
5. отказ очереди/разрыв link/отказ tail-callback/чужое поколение → `ABORT`
   вместо STOP (никогда не «полусделанное»);
6. следующее utterance после ABORT — после повторного рукопожатия hello/auth.

## 8. Тест-векторы (хост-таргет `hg_copots_tests`, 23/23 green)

- HKDF-SHA256 = RFC 5869 A.1 (реализация в мосту на ядре HMAC-SHA256; расписание
  pairKey/SAS/respKey/okKey — три вызова этого примитива). Вектор: IKM 22×0x0b,
  salt 00..0c, info f0..f9, OKM 42 байта `3cb25f25…5865` — сверено независимо.
- Фрейминг: `[len LE16][payload]` — `frame_text("hi")` → `02 00 'h' 'i'`;
  `frame_ctrl(PING)` → `01 00 04`.
- Порядок: 9 mic-кадров (360 мс) → `LISTEN_START`, 6 Opus-пакетов, `LISTEN_STOP`
  (5760 сэмплов = 6×960 без хвоста); 10 кадров → 6 пакетов + padded tail (7 записей).
- Подтверждённый хвост: 10 кадров → `audio.end` ставит tail-пакет WITH RESPONSE,
  STOP на проводе только после callback статуса 0 (red: до фикса STOP уходил
  сразу); отказ tail-callback → `ABORT`; отказ tail-очереди → `ABORT`; поздний
  callback мёртвого поколения → STOP не уходит.
- Гейт-матрица: не-шифрованный / не-authed / чужая эпоха / чужой phoneId / forget —
  аудио и App-доступ ноль во всех случаях.
- Запуск: `cmake --build <build> --target hg_copots_tests && ./hg_copots_tests`.
  Полный `hg_core_tests` побайтово совпадает с baseline-логом D1 (205 ok, затем
  унаследованный abort на settings-list — не связан с D2/D3).

## 9. Открытые вопросы ведущему

1. Утверждение §6 (маппинг TEXT) — «reply» и «transcript» как маршруты App-wire.
2. Подтверждение слота AUDIO 200 Б (§4) против 160 Б в CoPhone v2.
3. Нужен ли лимит «8 чатов» в каком-либо wire-сообщении (по решению владельца — нет).
4. Когда включать голосовой режим в продукте (после mutual-согласования контракта).
5. Явное поле эпохи/поколения линка в проводе: v2 его не несёт, актуальность пары
   доказывается транзитивно (RESP под текущим pairKey, §2.4) — достаточно ли
   этого, или ввести явный epoch в CTRL.
6. Явное объявление phoneId при reconnect: сейчас phoneId доказан только
   транзитивно через pairKey-соль; reconnect-сообщение с phoneId позволило бы
   сверять стабильный ID явно (решение ведущего, раунд 3).
7. SC-only: ЗАКРЫТО конфигурацией — `CONFIG_BT_NIMBLE_SM_SC_ONLY=1` в
   `boards/xiaozhi-cube-154/sdkconfig.defaults` (int-символ в Kconfig.in:169
   закреплённого SDK; effective `sdkconfig.xiaozhi-cube-154:1216` и
   `sdkconfig.h:442` = 1). NimBLE в этом режиме отвергает PAIR_REQ без
   SC-бита (ble_sm.c:2042) — legacy-паринг с MITM невозможен, «authenticated
   без SC» не существует. Остаточный вопрос снят; per-connection признак SC
   в проводе не требуется.
8. Сырой AUDIO без префикса длины (§4) против «ограниченной реассемблировки»
   в принятом capabilities.md — принять один из вариантов до интеграции.
