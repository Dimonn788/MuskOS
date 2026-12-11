# MuskOS — сайт 0.5.5 «Renew»

Статический лендинг MuskOS: Vite + React + TypeScript, только собственный CSS
(без Tailwind и UI-библиотек). Сборка кладётся в `dist/` и публикуется на
Lovable как обычное Vite-приложение.

## Структура

```
site/
├─ index.html                  # meta, OG, theme-color, точка входа
├─ package.json
├─ tsconfig*.json
├─ vite.config.ts
├─ public/
│  ├─ favicon.svg              # знак M / крылья
│  ├─ og.svg                   # картинка для соцсетей
│  ├─ robots.txt
│  ├─ sitemap.xml
│  └─ updates/
│     ├─ manifest.json         # контракт обновлений (см. ниже)
│     ├─ stable.json           # копия манифеста для канала stable
│     ├─ muskos-0.5.5renew-update.tar.gz
│     └─ README.txt            # служебная записка для канала обновлений
└─ src/
   ├─ main.tsx
   ├─ App.tsx
   ├─ config.ts                # SITE_CONFIG: isoUrl, ссылки, версия
   ├─ content.ts               # тексты, редакции, возможности, команды
   ├─ types.ts                 # тип и валидатор манифеста
   ├─ styles.css               # единственный глобальный CSS
   └─ components/
      ├─ Nav.tsx
      ├─ Hero.tsx
      ├─ InstallerMock.tsx     # макет установщика на JSX/CSS
      ├─ Stats.tsx
      ├─ Features.tsx
      ├─ Editions.tsx
      ├─ Updates.tsx           # fetch манифеста, fallback, терминал
      ├─ Download.tsx
      ├─ Footer.tsx
      ├─ Logo.tsx              # inline-SVG знак
      └─ icons.tsx             # inline-SVG иконки
```

Ссылка на ISO задаётся в одном месте — `src/config.ts`, константа
`SITE_CONFIG.isoUrl`. Значение по умолчанию:
`https://github.com/muskos/muskos/releases/latest`.

## Локальная разработка

```bash
npm install
npm run dev
```

Vite поднимет dev-сервер (по умолчанию `http://localhost:5173`). Манифест
доступен по `/updates/manifest.json` из папки `public/`.

## Сборка

```bash
npm run build     # tsc -b && vite build → dist/
npm run preview   # локальная проверка собранного dist/
```

Требуется Node.js 18+. Внешних шрифтов и ассетов нет: всё рисуется системным
стеком шрифтов и inline-SVG.

## Публикация на Lovable

1. Запушьте репозиторий на GitHub (папка `site/` — корень проекта).
2. Lovable → **Import GitHub repository**.
3. Framework: **Vite**. Build command: `npm run build`. Output: `dist`.
4. Publish. Домен: `https://muskos.lovable.app`.

Никаких переменных окружения и серверных функций не нужно — это статика.
Если Lovable спросит про Node, подойдёт версия 18 или новее.

## Как выпустить обновление

Обновление собирается автоматически из старого ISO и нового образа:

```bash
cd work-0.4.1
python build/make_update.py
# out/updates/muskos-<версия>-update.tar.gz + manifest.json
cp out/updates/* site/public/updates/
```

`make_update.py` сравнивает установленную систему 0.5.0 (читает её прямо из
ISO) с новой, упаковывает только изменённые файлы, считает SHA-256 и пишет
манифест. Для 0.5.5 это ~1,7 МБ вместо 240 МБ.

1. Положите архив в `public/updates/`.
2. Замените `public/updates/manifest.json` (схема ниже), укажите `size`
   в байтах, `sha256`, `url` и список `notes`.
3. `npm run build` и опубликуйте `dist/` (или закоммитьте и дайте Lovable
   пересобрать проект).
4. Проверьте `https://muskos.lovable.app/updates/manifest.json`.

Сайт читает манифест при загрузке через `fetch('/updates/manifest.json')`.
Если файл недоступен или не проходит валидацию, секция обновлений показывает
graceful fallback: последнюю известную версию, список изменений и кнопку
повтора.

## Схема манифеста

```json
{
  "version": "0.5.5renew",
  "codename": "Renew",
  "channel": "stable",
  "released": "2026-12-10",
  "min_version": "0.5.0",
  "size": 12345678,
  "sha256": "UPPERCASE_HEX_64",
  "url": "/updates/muskos-0.5.5renew-update.tar.gz",
  "notes": ["...", "..."]
}
```

| Поле          | Тип      | Описание                                              |
| ------------- | -------- | ----------------------------------------------------- |
| `version`     | string   | Полная версия, например `0.5.5renew`                  |
| `codename`    | string   | Кодовое имя релиза                                    |
| `channel`     | string   | `stable`, `beta` или `edge`                           |
| `released`    | string   | Дата в формате `YYYY-MM-DD`                           |
| `min_version` | string   | Минимальная версия, с которой возможен апдейт         |
| `size`        | number   | Размер архива в байтах                                |
| `sha256`      | string   | 64 hex-символа в верхнем регистре                     |
| `url`         | string   | Абсолютный путь или URL архива обновления              |
| `notes`       | string[] | Список изменений для сайта и клиента                  |

Плейсхолдер в репозитории заменён реальным манифестом 0.5.5renew: архив
занимает около 1,7 МБ, SHA-256 в манифесте совпадает с файлом в
`public/updates/`.

## Безопасность обновлений

- Архив скачивается только по HTTPS.
- Перед установкой `musk-update` сверяет SHA-256 архива с манифестом и
  отказывается применять повреждённый файл.
- Статические файлы из `public/updates/` хост отдаёт с CORS, поэтому манифест
  и архив доступны и сайту, и установленной системе.
