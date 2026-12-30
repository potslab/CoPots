# Синхронизация с GitHub

Репозиторий: **https://github.com/potslab/CoPots** (публичный).

Локальный путь: `/run/media/al/ARCHIVE/code/pusi/firmwares/CoPots`.
Копии на colife нет: CoPots ведётся только здесь.

## Что где лежит

| Место | Роль |
|---|---|
| `potslab/CoPots@main` | публичное зеркало |
| локальный `main` | единственная рабочая ветка |

## Ежедневный цикл

```bash
cd /run/media/al/ARCHIVE/code/pusi/firmwares/CoPots

# 1. подтянуть чужое
git fetch potslab main
git merge --ff-only potslab/main

# 2. дешёвый гейт: хост-тесты ядра, без платы
cd sdk/firmware
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release
cmake --build build/host -j8
./build/host/hg_core_tests        # счёт из кода возврата

# 3. одна сборка прошивки под нужную плату
cd esp32 && pio run -e xiaozhi-cube-154

# 4. публикация
cd ../.. && git push potslab main:main
```

Полный `pio run` без `-e` собирает 33 env из `platformio.ini` и занимает
десятки минут. Собирайте конкретную плату.

## GitHub Actions отключены

Прошивка собирается локально, решение владельца. Actions на репозитории
выключены, воркфлоу в дереве нет.

## Что не хранится в репозитории

`sdk/firmware/esp32/managed_components/` — 24 МБ стороннего кода (esp-opus,
esp_lcd_*, esp_websocket_client и прочее). Каталог восстанавливается
менеджером компонентов ESP-IDF из `main/idf_component.yml` при первой сборке.
Держать его в git значило бы копировать чужие репозитории и обновлять их
вручную.

Если после клонирования сборка падает на отсутствующем компоненте:

```bash
cd sdk/firmware/esp32
pio run -e xiaozhi-cube-154     # первый прогон скачает зависимости
```

`dependencies.lock` при этом остаётся в репозитории: он фиксирует версии,
которые реально собирались.

## Подпись коммитов

Коммиты подписываются аккаунтом `potslab`
(`362434179+potslab@users.noreply.github.com`). Коммиты до 2026-12-02
подписаны `teletonn`, история не переписывалась.

## Секреты

Токен в `~/.hermes/.env` (`GITHUB_TOKEN`) и в gh как `potslab`;
`gh auth setup-git` настроен. `.gitignore` закрывает `.env`, `secrets.h`,
`wifi_secrets.h`, `credentials.json`, `*.pem`, `*.key`, `*.p12`, `*.jks`,
`*.keystore`.

## Особенности этого репозитория

- Каталог `plugin/` — исходный плагин HerPots. CoPots его не использует,
  он остался от базовой линии. Не путать с `sdk/plugin/` (часть апстрима).
- Прошивка в `sdk/firmware` — форк hermes-gadget-sdk (MIT). Персонаж Потсик
  перенесён из PotsCharm (GPL-3.0), поэтому весь репозиторий
  GPL-3.0-or-later. Происхождение файлов: `NOTICE.md`.
- Ветка называется `main` и локально, и на GitHub, поэтому пуш простой:
  `git push potslab main:main`.