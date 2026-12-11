# Path of Building на macOS

## Сборка

Понадобятся Homebrew и инструменты командной строки Xcode. Если `xcode-select -p` выдаёт ошибку, установите инструменты командой `xcode-select --install`.

Откройте терминал в корне репозитория и выполните команды сборки.

```sh
brew install cmake pkgconf luajit luarocks raylib webp jpeg-turbo

pob_build_dir=/tmp/pob-macos
cmake -S c_runtime -B "$pob_build_dir"
cmake --build "$pob_build_dir" --parallel

luarocks --lua-version=5.1 --lua-dir="$(brew --prefix luajit)" \
  --tree="$pob_build_dir/rocks" install luautf8 0.3.0-1
luarocks --lua-version=5.1 --lua-dir="$(brew --prefix luajit)" \
  --tree="$pob_build_dir/rocks" install luasocket 3.1.0-1
luarocks --lua-version=5.1 --lua-dir="$(brew --prefix luajit)" \
  --tree="$pob_build_dir/rocks" install lua-curl 0.3.13-1
eval "$(luarocks --lua-version=5.1 --tree="$pob_build_dir/rocks" path)"
```

Исполняемый файл загружает Lua-код и ресурсы из `src` того репозитория, из которого его собрали.

## Открытие билда и проверка дерева

В этой копии репозитория PoB по умолчанию ищет локальные билды в `src/Builds/`. Если в **Options** задан **Build save path**, используйте этот каталог. Для проверки можно положить туда свой билд `.xml` или скопировать пример из `spec`.

```sh
mkdir -p src/Builds
cp -n spec/TestBuilds/3.13/OccVortex.xml src/Builds/
```

Если билд уже есть в каталоге, пропустите копирование. Запустите PoB в том же терминале.

```sh
"$pob_build_dir/pob"
```

В новом терминале снова задайте `pob_build_dir` и выполните команду `eval` из инструкции по сборке.

1. Если открыт `Unnamed build`, нажмите **<< Back** в левом верхнем углу. В списке дважды щёлкните по билду или выделите его и нажмите **Open**.
2. Нажмите **Tree**. На дереве должны быть видны узлы, соединения и иконки, рядом с деревом — элементы панели и текст.
3. Зажмите левую кнопку мыши на свободном месте дерева и потяните. Прокрутите колесо над деревом в обе стороны, чтобы изменить масштаб.
4. Наведите курсор на узел и проверьте, что подсказка показывает его название. При перемещении дерева проверьте, что узлы и соединения обрезаются на границе панели.

## Проверка headless-запуска

Выполните проверку из корня репозитория с тем же `LUA_CPATH`.

```sh
(
  cd src || exit 1
  export LUA_PATH='./?.lua;../runtime/lua/?.lua;../runtime/lua/?/init.lua;;'
  luajit -e 'dofile("HeadlessWrapper.lua"); assert(not __mainObject__.promptMsg, __mainObject__.promptMsg); assert(build)' </dev/null
)
```

Команда проверяет, что существующий Lua-запуск инициализировал модуль билда. Если PoB выставит `promptMsg` при запуске, проверка завершится с ошибкой и напечатает сообщение.
