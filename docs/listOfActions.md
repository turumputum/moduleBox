# listOfActions

Виртуальный слот выполняет файл команд из корня SD-карты. Каждая строка —
команда без имени устройства, например `relay_1/action/setVal:1`.
`delay_ms:1000` задает паузу в миллисекундах. Пустые строки и комментарии,
начинающиеся с `#` или `;`, пропускаются.

Флаги в `options`:

- `loopMode` — повторять текущий файл с начала после каждого прохода до `stop`.
- `executeToEnd` — при `stop` завершить текущий проход файла, включая паузы,
  затем остановиться. Без этого флага `stop` прерывает выполнение между
  командами и прерывает текущую паузу `delay_ms`.
- `disableOnStart` — запускать модуль выключенным до `action/enable:1`.

Оба новых флага по умолчанию выключены. `executeToEnd` работает и без `loopMode`.

Команды для слота 0:

```text
<deviceName>/listOfActions_0/action/execute:lights.txt
<deviceName>/listOfActions_0/action/stop
```

Для MQTT имя команды передается в топике, имя файла — в payload.
`stop` не требует параметров.

Повторные `execute` ставят файлы в очередь. `stop` очищает очередь запусков,
останавливает повторение и оставляет модуль включенным. При `executeToEnd`
новые `execute` до конца текущего прохода игнорируются. После остановки модуль
ждет нового `execute`, который начинает файл с первой строки. Положение в файле
не сохраняется. Команда `stop` во время простоя не влияет на новый запуск.

`action/enable:0` всегда немедленно прерывает текущий файл и очищает очередь,
включая режим `executeToEnd`. Уже переданные в executor команды не отменяются.

Проверка проигрывателя без оборудования:

```text
python tests/run_list_of_actions_tests.py
```

Нужен GCC или Clang. В Visual Studio Developer Command Prompt можно использовать
`python tests/run_list_of_actions_tests.py --cc cl`.

Проверки на контроллере выполняются скриптом
`pyTest/list_of_actions_test.py` через USB CDC и отдельный UART-отладчик:

```text
python pyTest/list_of_actions_test.py prepare --disk G:/ --com COM152 --debug-com COM156
python pyTest/list_of_actions_test.py run --disk G:/ --com COM152 --debug-com COM156
python pyTest/list_of_actions_test.py restore --disk G:/ --com COM152 --debug-com COM156
```

После `prepare` нужно загрузить актуальную прошивку и перезагрузить контроллер.
Перед повторным `run` также нужна перезагрузка для проверки `disableOnStart`.
На Windows для отключения тома в `prepare` и `restore` нужны права администратора.
Скрипт сохраняет исходные файлы, проверяет только виртуальные слоты и записывает
результаты и логи в `slot_test_logs/listOfActions`. После тестов нужно выполнить
`restore`, чтобы вернуть исходную конфигурацию и удалить тестовые сценарии.
