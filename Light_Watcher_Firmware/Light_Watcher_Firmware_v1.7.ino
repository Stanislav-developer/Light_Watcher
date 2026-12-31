/* Light-Watcher firmware v1.7
Repository: https://github.com/Stanislav-developer/Light_Watcher
Authors:
  Stanislav Turii (GitHub: https://github.com/Stanislav-developer || Youtube: https://www.youtube.com/@TehnoMaisterna)
  Noctyon (GitHub: https://github.com/Noctyon)
Date: 2026.12.1

НАЛАШТУВАННЯ ДЛЯ ЗАВАНТАЖЕННЯ ПРОШИВКИ (ESP32-C3):
У Tools:
1. Board: "ESP32C3 Dev Module"
2. USB CDC On Boot: "Enabled" (Обов'язково для Serial Monitor)
3. Partition Scheme: "Huge APP (3MB No OTA/1MB SPIFFS)"
4. Решта налаштувань: за замовчуванням

ДЛЯ ВХОДУ В РЕЖИМ ПРОШИВКИ:
1. Під'єднайте ESP32 до комп'ютера.
2. Затисніть кнопку BOOT.
3. Утримуючи BOOT, натисніть кнопку RESET (1 сек).
4. Відпустіть RESET, а потім відпустіть BOOT.

ВАЖЛИВО: На ESP32-C3 використовуйте ADC1 піни (GPIO 0, 1, 2, 3, 4, 5).
*/

//Підключення бібліотек
#include <WiFi.h> // Для роботи з WiFi (Вбудована)
#include <WiFiClientSecure.h>
#include <time.h> // Для роботи з часом (Вбудована)
#include <Preferences.h> // Для роботи з внутрішньою енергонезалежною пам'ятю (Вбудована)
#include <UniversalTelegramBot.h> // Telegram API (Потрібно встановити з пошуку Arduino IDE)
#include <WebServer.h> // Для веб-сервера
#include <DNSServer.h> // Для перенаправлення (DNS)

// Конфігурація пінів
#define readPin 3 // Аналоговий пін, вимірює рівень заряду на вході(детектує наявність електромережі). Можна використовувати будь який пін на 1АЦП

// Налаштування детекції електромережі
#define powerOnLevel 3000 // Рівень АЦП, вище якого вважаємо що світло з'явилось
#define powerOffLevel 2500 // Рівень АЦП, нижче якого вважаємо що світло зникло (гістерезис)
#define powerConfirmTime 500 // Скільки мс новий стан має триматись, щоб його підтвердити (захист від імпульсів блоків живлення)

// Якщо після запуску WiFi не під'єднався - пристрій по черзі то шукає роутер, то роздає точку доступу для переналаштування
// (моніторинг світла при цьому працює весь час)
#define setupAPDelay 300 // Скільки сек. шукаємо роутер перед запуском точки доступу (5 хв)
#define setupAPTime 300 // Скільки сек. працює точка доступу, якщо до неї ніхто не під'єднаний, перед новим пошуком роутера (5 хв)

// Дані для конфігурації(треба заповнити при налаштуванні у WEB інтерфейсі)
String  ssid = ""; // Назва WiFi мережі  
String  password = ""; // Пароль до WiFi мережі
String  botToken = ""; // API Токен бота
String  chatId = ""; // Чат ID власника бота 
String  groupId = ""; // Чат ID групи
String  threadId = ""; // ID гілки (топіка) у групі

const char* ntp1 = "pool.ntp.org"; // 1 NTP сервер реального часу
const char* ntp2 = "time.google.com"; // 2 NTP сервер реального часу(резерв)
const char* ntp3 = "time.cloudflare.com"; // 3 NTP сервер реального часу(резерв)

//Об'єкти:
Preferences preferences; // Створюємо об'єкт для роботи з preferences
WiFiClientSecure client; // Створюємо об'єкт для передачі та отримання повідомлень з Telegram.
UniversalTelegramBot bot(botToken, client); // Об'єкт для бота
WebServer server(80); // Об'єкт для веб-сервера
DNSServer dnsServer;  // Об'єкт для DNS сервера

// Глобальні змінні
bool powerStatus = true; // Підтверджений(відфільтрований) стан: true - мережа присутня, false - мережа відсутня
bool messageFlag = false; // true - повідомлення про відключення вже надіслано, false - повідомлення ще не надіслано
bool lastOutageDetect; // Останнє детектування зникнення електромережі, потрібне на випадок якщо батарея розрядиться
bool missMessage; // Прапорець який вказує що є відкладені повідомлення, які не надіслались
bool configConfirmed; // true - з поточною конфігурацією хоч раз успішно надіслано повідомлення (зберігається у Preferences)
bool offTimePending; // true - світло зникло до синхронізації часу, час відключення треба уточнити
bool onTimePending; // true - світло з'явилось до синхронізації часу, час появи треба уточнити
bool offInThisBoot; // true - відключення почалось під час поточної роботи пристрою (тривалість рахуємо по millis)
bool onInThisBoot; // true - світло з'явилось під час поточної роботи пристрою (скільки світло було рахуємо по millis)
bool powerChanging; // true - помічено зміну стану світла, чекаємо підтвердження (в цей час не опитуємо Telegram)
bool wifiConnectedOnce; // true - з моменту запуску WiFi хоч раз під'єднався
bool setupAPActive; // true - зараз працює точка доступу для переналаштування (пристрій не шукає роутер)
uint32_t wifiModeSwitchTime; // Час (millis) останнього перемикання між пошуком роутера та точкою доступу
uint16_t powerOutageCount = 0; // К-сть відключень електроенергії за весь час(зберігається у Preferences)

uint32_t powerOffTime = 0; // Час відключення світла в мілісекундах (millis)
uint32_t powerOnTime = 0; // Час появи світла в мілісекундах (millis)
time_t powerOffTimestamp = 0; // Unix timestamp відключення
time_t powerOnTimestamp = 0; // Unix timestamp появи світла (зберігається у Preferences)
time_t currentTimestamp = 0; // Поточний Unix timestamp для розрахунків

String currentTZ = ""; // Поточний часовий пояс (EEST-2 або EEST-3)
String powerOffFormattedTime = ""; // Відформатований час відключення (дд.мм.рррр чч:хх:сс)
String powerOnFormattedTime = ""; // Відформатований час появи світла (дд.мм.рррр чч:хх:сс)
String lastMissMessage = ""; // Змінна у якій лежать сформовані повідомлення, які не вдалося надіслати(якщо інтернет був відсутній)

// HTML код розмітки WEB Інтерфейсу
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Light Watcher Setup</title>
  <style>
    body {
      font-family: system-ui, -apple-system, sans-serif;
      background: #ffffff;
      margin: 0;
      padding: 0;
      display: flex;
      flex-direction: column;
      min-height: 100vh;
    }
    
    form {
      display: flex;
      flex-direction: column;
      flex: 1;
    }
    
    .header {
      background: #0057B8;
      color: #fff;
      padding: 30px 20px;
      text-align: center;
      border-bottom: 4px solid #FFD700;
    }
    
    .header h2 {
      margin: 0;
      font-size: 24px;
    }
    
    .header p {
      margin: 8px 0 0;
      font-size: 14px;
      opacity: 0.9;
    }
    
    .content {
      padding: 30px 20px;
      width: 100%;
      max-width: 400px;
      margin: 0 auto;
      box-sizing: border-box;
      flex: 1;
    }
    
    label {
      font-size: 13px;
      font-weight: 600;
      color: #555;
      display: block;
      margin-bottom: 6px;
    }
    
    input {
      width: 100%;
      padding: 12px 15px;
      margin-bottom: 18px;
      box-sizing: border-box;
      border: 1px solid #dcdcdc;
      border-radius: 8px;
      font-size: 15px;
      outline: none;
      transition: 0.2s;
      background: #fafafa;
    }
    
    input:focus {
      border-color: #0057B8;
      background: #fff;
      box-shadow: 0 0 0 3px rgba(0, 87, 184, 0.12);
    }
    
    .btn {
      width: 100%;
      background: #0057B8;
      color: #fff;
      border: none;
      border-radius: 8px;
      padding: 15px;
      font-size: 16px;
      font-weight: bold;
      cursor: pointer;
      margin-top: 10px;
      transition: 0.2s;
    }
    
    .btn:hover {
      background: #004494;
    }
    
    .footer {
      margin-top: 40px;
      text-align: center;
      font-size: 13px;
      color: #888;
      border-top: 1px solid #eee;
      padding-top: 20px;
      padding-bottom: 20px;
    }
    
    .footer a {
      color: #0057B8;
      text-decoration: none;
      font-weight: 600;
    }
  </style>
</head>
<body>
  <form action="/save" method="POST">
    <div class="header">
      <h2>Light Watcher v1.7</h2>
    </div>
    
    <div class="content">
      <label>WiFi Назва (SSID)</label>
      <input type="text" name="ssid" placeholder="Назва мережі" required>
      
      <label>WiFi Пароль</label>
      <input type="password" name="pass" placeholder="Порожньо, якщо мережа без пароля" pattern=".{8,63}" title="Пароль WiFi: від 8 до 63 символів, або залиште порожнім для відкритої мережі">
      
      <label>Telegram Bot Token</label>
      <input type="text" name="token" placeholder="Токен бота" required>
      
      <label>Власник (Chat ID)</label>
      <input type="text" name="owner" placeholder="Telegram ID власника" required>
      
      <label>Група (Group ID)</label>
      <input type="text" name="group" placeholder="З мінусом, напр. -123456... (необов'язково)">

      <label>Гілка групи (Thread ID)</label>
      <input type="text" name="thread" placeholder="ID гілки, напр. 123 (необов'язково)">

      <input type="submit" class="btn" value="ЗБЕРЕГТИ">
      
      <div class="footer">
        Developed by <a href="https://github.com/Stanislav-developer" target="_blank">Stanislav Turii</a> and <a href="https://github.com/Noctyon" target="_blank">Noctyon</a><br>
        <a href="https://github.com/Stanislav-developer/Light_Watcher" target="_blank">GitHub Repository</a>
      </div>
    </div>
  </form>
</body>
</html>
)rawliteral";

const char response_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
  <head>
    <meta charset="utf-8" />
    <style>
      body {
        font-family: Arial, sans-serif;
        text-align: center;
        background-color: #ffffff;
        margin: 0;
        padding: 0;
      }

      h1 {
        color: green;
        margin-top: 50px;
      }

      p {
        font-size: 18px;
        margin-top: 20px;
      }
    </style>
  </head>
  <body>
    <h1>✅ Данні збережено! ✅</h1>
    <p>Пристрій перезавантажується...</p>
    <p>Закрийте цю сторінку</p>
  </body>
</html>
)rawliteral";

// Функція відображення сторінки
void handleRoot() {
  server.send(200, "text/html", index_html);
}

// Функція збереження даних
void handleSave() {
  String token = server.arg("token"); // Токен бота
  String owner = server.arg("owner"); // ID власника
  String group = server.arg("group"); // ID групи
  String thread = server.arg("thread"); // ID гілки групи
  // Прибираємо випадкові пробіли та переноси рядка при копіюванні
  token.trim();
  owner.trim();
  group.trim();
  thread.trim();

  preferences.putString("ssid", server.arg("ssid"));

  // Якщо пароль не введено - видаляємо старий з пам'яті і під'єднуємось до мережі як до відкритої
  if (server.arg("pass").length() > 0) {
    preferences.putString("pass", server.arg("pass"));
  } else {
    preferences.remove("pass");
  }
  preferences.putString("token", token);
  preferences.putString("chatId", owner);

  // Якщо поле порожнє - видаляємо старе значення з пам'яті (актуально при переналаштуванні)
  if (group.length() > 0) {
    preferences.putString("groupId", group);
  } else {
    preferences.remove("groupId");
  }

  if (thread.length() > 0) {
    preferences.putString("threadId", thread);
  } else {
    preferences.remove("threadId");
  }

  preferences.putBool("cfgOk", false); // Нову конфігурацію ще не перевірено відправкою повідомлення

  server.send(200, "text/html", response_html);
  delay(2000);
  ESP.restart();
}

// Функція зчитування рівня напруги на вході (середнє з 8 вимірювань для захисту від шумів)
uint16_t readPowerLevel() {
  uint16_t sum = 0;
  for (uint8_t i = 0; i < 8; i++) {
    sum += analogRead(readPin);
  }
  return sum / 8;
}

// Функція перевірки стану електромережі з фільтрацією (захист від брязкоту та імпульсів блоків живлення)
bool checkPowerStatus() {
  static uint32_t changeStartTime = 0; // Час (millis) коли вперше помітили інший стан

  uint16_t level = readPowerLevel();
  bool newStatus = powerStatus ? (level >= powerOffLevel) : (level >= powerOnLevel); // Гістерезис: різні пороги на зникнення та появу

  if (newStatus == powerStatus) {
    powerChanging = false; // Стан не змінився або це був короткий імпульс
  } else if (!powerChanging) {
    powerChanging = true; // Помітили інший стан, починаємо відлік
    changeStartTime = millis();
  } else if (millis() - changeStartTime >= powerConfirmTime) {
    powerChanging = false;
    powerStatus = newStatus; // Новий стан тримається довше ніж powerConfirmTime - підтверджуємо
  }

  return powerStatus; // Повертає true якщо електромережа присутня
}

//Налаштування літнього/зимового часу
void applyTimezone(String tz) {
  setenv("TZ", tz.c_str(), 1); // Встановлюємо часовий пояс у системі (конвертуємо String → const char*)
  tzset(); // Застосовуємо зміни часового поясу
  currentTZ = tz; // Зберігаємо поточний часовий пояс
}

// Конвертація секунд Unix timestamp у кількість днів, годин, хвилин.
String formatDuration(time_t seconds) {
  String result = "";
  uint16_t days = seconds / 86400;
  uint8_t hours = (seconds % 86400) / 3600;
  uint8_t minutes = (seconds % 3600) / 60;
  
  if (days > 0) {
    result += String(days) + " д. ";
  }
  if (hours > 0 || days > 0) {
    result += String(hours) + " год. ";
  }
  if (minutes > 0 || hours > 0 || days > 0) {
    result += String(minutes) + " хв. ";
  }
  if (minutes < 10 && hours == 0 && days == 0) {
    result += String(seconds % 60) + " сек.";
  }
  
  return result; // повертаємо рядок із вже відформатованим часом, приклад: 7 год. 22 хв.
}

// Перевірка чи синхронізовано час з NTP (до синхронізації час ESP32 рахується від 1970 року)
bool timeSynced() {
  return time(nullptr) > 1700000000;
}

// Перерахунок моменту події (millis) у Unix timestamp. Працює тільки після синхронізації часу
time_t millisToTimestamp(uint32_t eventMillis) {
  return time(nullptr) - (time_t)((millis() - eventMillis) / 1000);
}

// Форматування Unix timestamp у дату та час (shortFormat - тільки чч:хх)
String formatTimestamp(time_t timestamp, bool shortFormat) {
  if (timestamp < 1700000000) {
    return "??:??"; // Час невідомий
  }

  struct tm timeinfo;
  localtime_r(&timestamp, &timeinfo); // Переводимо у місцевий час з урахуванням часового поясу

  char timeStr[20]; // Створюємо масив символів для запису дати та часу
  strftime(timeStr, sizeof(timeStr), shortFormat ? "%H:%M" : "%d.%m.%Y %H:%M:%S", &timeinfo); // Заповнюємо масив

  return String(timeStr);
}

// Час події для повідомлення. Якщо час ще не синхронізовано - ставимо мітку, яку замінимо на реальний час перед відправкою
String eventTime(uint32_t eventMillis, bool shortFormat) {
  if (timeSynced()) {
    return formatTimestamp(millisToTimestamp(eventMillis), shortFormat);
  }
  return String("{#") + (shortFormat ? "H" : "T") + String(eventMillis) + "}";
}

// Тривалість відключення від збереженого часу відключення до події (eventMillis). Якщо час не синхронізовано - ставимо мітку
String durationSince(time_t offTimestamp, uint32_t eventMillis) {
  if (offTimestamp < 1700000000) {
    return "Невідомо"; // Час відключення не встиг синхронізуватись
  }
  if (timeSynced()) {
    time_t seconds = millisToTimestamp(eventMillis) - offTimestamp;
    return formatDuration(seconds > 0 ? seconds : 0);
  }
  return "{#D" + String(eventMillis) + "_" + String((uint32_t)offTimestamp) + "}";
}

// Заміна міток часу у повідомленні на реальний час (викликається перед відправкою)
String resolveTimes(String message) {
  int16_t start = message.indexOf("{#");

  while (start >= 0) {
    int16_t end = message.indexOf("}", start);
    if (end < 0) {
      break;
    }

    char type = message.charAt(start + 2); // T - дата і час, H - тільки чч:хх, D - тривалість
    String data = message.substring(start + 3, end);
    uint32_t eventMillis = strtoul(data.c_str(), NULL, 10);
    String value;

    if (type == 'D') {
      time_t offTimestamp = strtoul(data.substring(data.indexOf('_') + 1).c_str(), NULL, 10);
      value = timeSynced() ? durationSince(offTimestamp, eventMillis) : "невідомо";
    } else if (timeSynced()) {
      value = formatTimestamp(millisToTimestamp(eventMillis), type == 'H');
    } else {
      // Час так і не синхронізувався - пишемо скільки часу минуло (millis рахуються завжди правильно)
      uint32_t seconds = (millis() - eventMillis) / 1000;
      if (seconds < 60) {
        value = "Щойно";
      } else {
        value = formatDuration(seconds);
        value.trim(); // Прибираємо пробіл у кінці
        value = "≈" + value + " тому";
      }
    }

    message = message.substring(0, start) + value + message.substring(end + 1);
    start = message.indexOf("{#");
  }

  return message;
}

// Тривалість поточного відключення (для відповіді "Світло є чи нема?")
String outageDuration() {
  if (offInThisBoot) {
    return formatDuration((millis() - powerOffTime) / 1000); // Відключення почалось під час роботи - millis точні
  }
  if (timeSynced() && powerOffTimestamp > 1700000000) {
    return formatDuration(time(nullptr) - powerOffTimestamp); // Пристрій перезапускався - рахуємо від збереженого часу
  }
  return "Щонайменше " + formatDuration(millis() / 1000);
}

// Скільки часу світло було до відключення (eventMillis - момент відключення, для повідомлення "СВІТЛО ВИМКНУЛИ")
String lightOnDuration(uint32_t eventMillis) {
  if (onInThisBoot) {
    return formatDuration((eventMillis - powerOnTime) / 1000); // Світло з'явилось під час роботи - millis точні
  }
  if (powerOnTimestamp > 1700000000) {
    return durationSince(powerOnTimestamp, eventMillis); // Пристрій перезапускався при наявному світлі - рахуємо від збереженого часу
  }
  return "Щонайменше " + formatDuration(eventMillis / 1000); // Час появи світла невідомий (перший запуск) - рахуємо від запуску пристрою
}

// Уточнення часу подій, які сталися до синхронізації часу (викликається постійно в loop)
void fixEventTimes() {
  if (!timeSynced()) {
    return;
  }

  if (offTimePending) {
    offTimePending = false;
    powerOffTimestamp = millisToTimestamp(powerOffTime);
    preferences.putUInt("pwrOffTmstmp", powerOffTimestamp); // Зберігаємо уточнений час на випадок розряду акумулятора
    powerOffFormattedTime = formatTimestamp(powerOffTimestamp, false);
    Serial.println("Час відключення уточнено: " + powerOffFormattedTime);
  }

  if (onTimePending) {
    onTimePending = false;
    powerOnTimestamp = millisToTimestamp(powerOnTime);
    preferences.putUInt("lastOnTmstmp", powerOnTimestamp); // Зберігаємо уточнений час появи світла (для "Світло було")
    powerOnFormattedTime = formatTimestamp(powerOnTimestamp, false);
    Serial.println("Час появи світла уточнено: " + powerOnFormattedTime);
  }
}

// Функція відправки повідомлення у групу (у гілку, якщо її ID вказано)
bool sendToGroup(String message) {
  if (groupId.length() == 0) {
    return false; // Групу не вказано
  }

  DynamicJsonDocument payload(message.length() + 512); // Документ для запиту (ArduinoJson вже підключений бібліотекою Telegram)
  payload["chat_id"] = groupId;
  payload["text"] = message;
  payload["parse_mode"] = "HTML";
  if (threadId.length() > 0) {
    payload["message_thread_id"] = threadId.toInt(); // Надсилаємо у конкретну гілку групи
  }

  return bot.sendPostMessage(payload.as<JsonObject>()); // true якщо повідомлення надіслалось успішно
}

// Функція відправки повідомлення власнику та у групу. Повертає true якщо хоча б одне повідомлення надіслалось
bool sendToAll(String message) {
  if (WiFi.status() != WL_CONNECTED) {
    return false; // Без WiFi навіть не пробуємо (бібліотека до 8 сек намагається надіслати кожне повідомлення)
  }

  message = resolveTimes(message); // Підставляємо реальний час замість міток

  bool ok1 = bot.sendMessage(chatId, message, "HTML"); //Записуємо true якщо повідомлення надіслалось успішно
  bool ok2 = sendToGroup(message); //Записуємо true якщо повідомлення надіслалось успішно

  return ok1 || ok2;
}

// Функція додавання повідомлення у чергу відкладених (надішлеться як тільки з'явиться WiFi та інтернет)
void queueMessage(String message) {
  if (missMessage && lastMissMessage.length() + message.length() < 1000) {
    lastMissMessage += "\n\n" + message; // Додаємо до вже відкладених повідомлень
  } else {
    lastMissMessage = message; // Черга порожня або задовга - залишаємо тільки найновіше повідомлення
  }
  missMessage = true;
}

// Функція запуску DNS та WEB сервера (спільна для обох режимів налаштування)
void startWebServer() {
  // DNS сервер для автоматичного перенаправлення (Captive Portal)
  dnsServer.start(53, "*", WiFi.softAPIP());

  // Веб сервер (маршрути реєструємо лише один раз, бо точка доступу може запускатись кілька разів)
  static bool routesAdded = false;
  if (!routesAdded) {
    server.on("/", handleRoot);
    server.on("/save", handleSave);
    server.onNotFound(handleRoot); // Будь-яка адреса перекидає на головну
    routesAdded = true;
  }
  server.begin();

  Serial.println("Точка доступу створена. IP: " + WiFi.softAPIP().toString());
}

// Функція перевірки та підтримки стабільного WiFi з'єднання
void checkWiFi() {
  static uint32_t lastWiFiCheck = 0;
  static uint32_t wifiLostTime = 0; // Час (millis) коли пропало WiFi з'єднання
  static bool wifiLost = false; // true - WiFi з'єднання відсутнє
  uint8_t interval = 15; // Інтервал перевірки в секундах

  if (WiFi.status() != WL_CONNECTED) {
    if (!wifiLost) {
      wifiLost = true;
      wifiLostTime = millis(); // Запам'ятовуємо коли пропав WiFi
    }
    // Перші 10 хв (поки вантажиться роутер) пробуємо під'єднатись часто, далі рідше
    if (millis() - wifiLostTime > 600000) {
      interval = 60;
    }
  } else {
    wifiLost = false;
    wifiConnectedOnce = true;
  }

  // Після запуску WiFi так і не під'єднався (роутер замінили або змінили пароль): по черзі 5 хв шукаємо роутер і 5 хв роздаємо точку доступу
  if (!wifiConnectedOnce) {
    if (!setupAPActive && millis() - wifiModeSwitchTime > setupAPDelay * 1000) {
      WiFi.disconnect(); // Припиняємо пошук роутера
      WiFi.mode(WIFI_AP); // Тільки точка доступу
      WiFi.softAP("Light-Watcher-Setup"); // Назва точки доступу(без паролю)
      startWebServer();
      setupAPActive = true;
      wifiModeSwitchTime = millis();
      Serial.println("Роутер не знайдено. Точку доступу для переналаштування запущено, моніторинг продовжується");
    }
    // Точку доступу вимикаємо лише якщо до неї ніхто не під'єднаний (не обриваємо налаштування з телефона)
    else if (setupAPActive && millis() - wifiModeSwitchTime > setupAPTime * 1000 && WiFi.softAPgetStationNum() == 0) {
      server.stop();
      dnsServer.stop();
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA); // Тільки клієнт
      WiFi.begin(ssid.c_str(), password.c_str()); // Знову шукаємо збережений роутер
      setupAPActive = false;
      wifiModeSwitchTime = millis();
      Serial.println("Точку доступу вимкнено, знову шукаємо роутер");
    }
  }

  if (millis() - lastWiFiCheck > interval * 1000) {
    lastWiFiCheck = millis(); // Оновлюємо таймер

    if (WiFi.status() != WL_CONNECTED) {
      // Поки працює точка доступу - роутер не шукаємо (пристрій або клієнт, або точка доступу)
      if (setupAPActive) {
        return;
      }
      Serial.println("WiFi втрачено");
      Serial.println("Перепід'єднання до WiFi... Наступна спроба через " + String(interval) + " сек");

      WiFi.reconnect(); // Функція перепід'єднання
      return;
    }

    // Якщо WiFi є, а час ще не синхронізовано (роутер вантажився) - повторно запускаємо синхронізацію з NTP
    if (!timeSynced()) {
      Serial.println("Час не синхронізовано, повторний запит до NTP...");
      configTime(0, 0, ntp1, ntp2, ntp3);
      applyTimezone(currentTZ); // configTime скидає часовий пояс, тому встановлюємо його знову
    }

    // Перевірка: якщо у нас є відкладені повідомлення, які не надіслались поки WiFi або інтернет був відсутній
    if (missMessage) {
      // Даємо час на синхронізацію (до 2 перевірок), щоб у повідомленнях був реальний час, а не "≈ N хв тому"
      static uint8_t syncWaitCount = 0;
      if (!timeSynced() && lastMissMessage.indexOf("{#") >= 0 && syncWaitCount < 2) {
        syncWaitCount++;
        Serial.println("Чекаємо синхронізацію часу перед відправкою відкладених повідомлень...");
        return;
      }
      syncWaitCount = 0;

      if (sendToAll(lastMissMessage)) {
        missMessage = false; // Скидаємо прапорець, щоб знову не надсилати це повідомлення
        lastMissMessage = "";
        Serial.println("Відкладені повідомлення надіслано (із затримкою)");
      } else {
        Serial.println("Не вдалося відправити. Ще одна спроба через " + String(interval) + " сек...");
      }
      return;
    }
  }
}

// Функція запуску точки доступу ESP32 та відображення WEB сервера
void launchWebServer() {
   // Запуск точки доступу
    WiFi.mode(WIFI_AP);
    WiFi.softAP("Light-Watcher-Setup"); // Назва точки доступу(без паролю)
    startWebServer();

    // Вічний цикл веб-сервера (код далі не піде, поки не збережуться дані)
    while (true) {
      dnsServer.processNextRequest();
      server.handleClient();
      delay(5); // Невелика затримка для стабільності
    }
}

// Функція обробки вхідних повідомлень
void handleNewMessages() {
  String chat_id = String(bot.messages[0].chat_id); // Отримуємо chatID користувача або групи
  String text = bot.messages[0].text; // Отримуємо текст повідомлення
  String from_name = bot.messages[0].from_name; // Отримуємо ім'я користувача
  String message;
  bool reset = false;

  Serial.println("Отримано: " + text + " від " + from_name + " ID: " + chat_id);

  // Ігноруємо повідомлення надіслані до запуску пристрою (щоб після перезапуску повторно не виконати /restart чи /clear_data)
  time(&currentTimestamp);
  if (!timeSynced() || bot.messages[0].date.toInt() < currentTimestamp - (time_t)(millis() / 1000)) {
    Serial.println("Повідомлення старе або час ще не синхронізовано, пропускаємо");
    return;
  }

  //Повідомлення "Світло є чи нема?" публічне.
  if((chat_id == chatId || chat_id == groupId) && text == "Світло є чи нема?"){
    if(checkPowerStatus()) {
      message = "🟢 <b>СВІТЛО Є!</b>\n\n"
        "🕐 Час відновлення: " + powerOnFormattedTime + "\n";
    } else {
      message = "🔴 <b>СВІТЛА НЕМАЄ :(</b>\n\n"
        "⏱ Тривалість відключення: " + outageDuration() + "\n"
        "🕐 Час відключення: " + powerOffFormattedTime;
    }
  }

  // Приватні повідомлення, може писати тільки власник бота.
  if (chat_id == chatId && text != "Світло є чи нема?") {
    if (text == "/help") {
      message = "👋 Привіт, " + from_name + "!\n\n"
      "Доступні команди:\n"
      "/info - Про бота\n"
      "/status - Стан системи\n"
      "/set_summer_time - Встановити літній час\n"
      "/set_winter_time - Встановити зимовий час\n"
      "/clear_data  - Очистити конфігурацію та статистику\n"
      "/restart - Віддалений перезапуск бота\n\n"
      "Світло є чи нема? - поточний стан світла (працює і в групі)";
    }
    
    else if (text == "/info") {
      message = "⚡ <b>Light Watcher</b> v1.7\n\n"
      " <b>Автоматичний моніторинг електромережі</b>\n"
      " 🤖 Що робить бот:\n"
      " • Повідомляє про відключення світла\n"
      " • Рахує час без електрики\n"
      " • Працює від акумулятора\n"
      " • Зберігає статистику\n\n"
      " • Сторінка проєкту:\n"
      " 📦 <a href='https://github.com/Stanislav-developer/Light_Watcher'>GitHub Repository</a>";
    }
    
    else if (text == "/status") {
      message = "📟 Стан системи: \n";
      if (checkPowerStatus()) {
        message += "💡 Електромережа: <b>ПРИСУТНЯ</b> ✅\n";
      } else {
        message += "💡 Електромережа: <b>ВІДСУТНЯ</b> ⚠️\n";
      }
      message += "К-сть вимкнень електроенергії: " + String(powerOutageCount) + "\n"
        "🕐 Поточний час: " + formatTimestamp(time(nullptr), false) + "\n";
      if(currentTZ == "EEST-3") {
        message += "☀️ Встановлено літній час.\n";
      } else {
        message += "❄️ Встановлено зимовий час.\n";
      }
      message += "⏱ Пристрій працює: " + formatDuration(millis() / 1000); // К-сть секунд конвертуємо у дні, години, хвлини...
    }
    
    else if (text == "/set_summer_time") {
      currentTZ = "EEST-3";
      preferences.putString("tz-rule", currentTZ);
      applyTimezone(currentTZ);
      message = "Встановлено літній час ☀️";
    }

    else if (text == "/set_winter_time") {
      currentTZ = "EEST-2";
      preferences.putString("tz-rule", currentTZ);
      applyTimezone(currentTZ);
      message = "Встановлено зимовий час ❄️";
    }
    
    else if (text == "/clear_data") {
      preferences.clear(); // Очищення даних у енергонезалежній пам'яті
      message = "Конфігурацію та статистику очищено. Запуск у режим конфігурації";
      reset = true; // Кидаємо ESP32 у reset
    }
    
    else if (text == "/restart") {
      message = "Перезапуск...";
      reset = true; // Кидаємо ESP32 у reset
    }
    
    else {
      message = "❓ Невідома команда. Список команд: /help";
    }
  }

  // Надсилаємо відповідь тільки якщо вона є (інакше бібліотека до 8 сек намагається надіслати порожнє повідомлення)
  if (message.length() > 0) {
    if (chat_id == groupId) {
      sendToGroup(message); // Відповідь у групу (у гілку, якщо вказана)
    } else {
      bot.sendMessage(chat_id, message, "HTML");
    }
  }

  // Перезапуск після відправки відповіді, щоб власник отримав підтвердження
  if (reset) {
    reset = false;
    delay(100);
    ESP.restart();
  }
}

// Основна функція моніторингу та обробки повідомлень
void mainLogic() {
  bool currentPowerStatus = checkPowerStatus(); // Перевіряємо стан електромережі

  if (!currentPowerStatus && !messageFlag) { // Якщо світло вимкнули
    messageFlag = true;
    offInThisBoot = true; // Відключення почалось під час роботи пристрою
    powerOffTime = millis();

    // Зберігаємо Unix timestamp коли вимкнули світло для подальших розрахунків (якщо час не синхронізовано - уточнимо пізніше)
    offTimePending = !timeSynced();
    powerOffTimestamp = offTimePending ? 0 : millisToTimestamp(powerOffTime);
    preferences.putUInt("pwrOffTmstmp", powerOffTimestamp);
    lastOutageDetect = true; // Встановлюємо на true що вимкнення вже відбулося
    preferences.putBool("lastUotDetect", lastOutageDetect);

    powerOffFormattedTime = formatTimestamp(powerOffTimestamp, false); // Отримуємо точну дату та час коли вимкнули світло

    powerOutageCount++; // Збільшуємо к-сть вимкнень світла на 1
    preferences.putUInt("powerOutageCnt", powerOutageCount);

    String message = "🔴 " + eventTime(powerOffTime, true) +" <b>СВІТЛО ВИМКНУЛИ</b>\n\n"
      "⏱ Світло було: " + lightOnDuration(powerOffTime);
    
    if (sendToAll(message)) { //Відсилаємо повідомлення у бота та у групу
      Serial.println("Повідомлення про відключення надіслано");
    } else {
      queueMessage(message); // Надішлемо як тільки з'явиться WiFi та інтернет
      Serial.println("Повідомлення про відключення НЕ надіслано, додано в чергу");
    }
  }

  else if (currentPowerStatus && messageFlag) { // Якщо світло увімкнули
    messageFlag = false;
    powerOnTime = millis();
    // Зберігаємо Unix timestamp коли увімкнули світло для подальших розрахунків (якщо час не синхронізовано - уточнимо пізніше)
    onInThisBoot = true; // Світло з'явилось під час роботи пристрою
    onTimePending = !timeSynced();
    powerOnTimestamp = onTimePending ? 0 : millisToTimestamp(powerOnTime);
    preferences.putUInt("lastOnTmstmp", powerOnTimestamp); // Зберігаємо час появи світла (для "Світло було" після перезапуску)

    lastOutageDetect = false; // Скидаємо прапорець
    preferences.putBool("lastUotDetect", lastOutageDetect);

    // Тривалість: якщо відключення почалось під час роботи - рахуємо по millis, якщо пристрій перезапускався - від збереженого часу
    String duration = offInThisBoot ? formatDuration((powerOnTime - powerOffTime) / 1000) : durationSince(powerOffTimestamp, powerOnTime);
    powerOnFormattedTime = formatTimestamp(powerOnTimestamp, false);

    String message = "🟢 " + eventTime(powerOnTime, true) + " <b>СВІТЛО З'ЯВИЛОСЯ</b>\n\n"
      "⏱ Тривалість відключення: " + duration + "\n";

    // Перевіряємо наявність WiFi мережі
    if (WiFi.status() != WL_CONNECTED) {
      message += "Світло вимкнули: " + (offTimePending ? eventTime(powerOffTime, false) : powerOffFormattedTime) + "\n"
        "📵 Мережа WiFi була відсутня";
      queueMessage(message); // Архівуємо повідомлення, щоб відправити його як тільки WiFi з'явиться
      Serial.println("Повідомлення про відновлення НЕ надіслано");
    } else if (sendToAll(message)) {
      Serial.println("Повідомлення про відновлення надіслано");
    } else {
      queueMessage(message); // WiFi є, але інтернет ще не з'явився (роутер вантажиться)
      Serial.println("Повідомлення про відновлення НЕ надіслано, додано в чергу");
    }
  }

  // Перевіряємо наявність нових повідомлень кожну секунду (тільки якщо є WiFi і не чекаємо підтвердження зміни світла,
  // бо запит до Telegram триває 1-2 сек і затримав би повідомлення про світло)
  static uint32_t lastBotCheck;
  if (WiFi.status() == WL_CONNECTED && !powerChanging && millis() - lastBotCheck > 1000) {
    lastBotCheck = millis();
    if (bot.getUpdates(-1)) { // Читаємо тільки останнє надіслане повідомлння з черги
      handleNewMessages();  // Якщо повідомлення є, відсилаємо його на обробку
    }
  }
}

// Функція у якій код виконується лише раз при старті програми
void setup() {

  pinMode(readPin, INPUT);
  analogSetAttenuation(ADC_11db); // За верхню межу АЦП беремо 3.3В

  // Налаштування запасної кнопки скидання скидання конфігураціїї (кнопка Boot на ESP32-C3 зазвичай GPIO 9, на інших платах ESP це GPIO 0)
  pinMode(9, INPUT_PULLUP);

  Serial.begin(115200);
  Serial.println("Запуск Light Watcher");
  
  preferences.begin("light-watcher"); // Ініціалізуємо namespace для роботи з preferences

  delay(3000); // Невелика затримка перед тим як користувач затисне кнопку boot для оновлення конфігурації

  // Якщо при запуску затиснута кнопка BOOT (GPIO 9) - запускаємо WEB Сервер для кофігурації
  if (!digitalRead(9)) {
    Serial.println("Кнопка Boot затиснута. Запуск конфігурації...");
    launchWebServer();
  }

  // Завантаження даних у змінні
  ssid = preferences.getString("ssid", ssid);
  password = preferences.getString("pass", password);
  botToken = preferences.getString("token", botToken);
  chatId = preferences.getString("chatId", chatId);
  groupId = preferences.getString("groupId", groupId);
  threadId = preferences.getString("threadId", threadId);

  // Перевіряємо, чи дійсно є дані конфігурації
  if (ssid == "" || botToken == "" || chatId == "") { // Пароль може бути порожнім (відкрита мережа)
    Serial.println("Дані конфігурації відсутні. Запуск Web Server");
    launchWebServer(); // Запускаємо WEB Сервер для конфігурації
  }

  //Якщо ми тут - значить конфігурація завершилася
  Serial.println("Конфігурацію завантажено.");
  
  // Оновлюємо токен бота (бо бібліотека могла ініціалізуватись з пустим)
  bot.updateToken(botToken);

  // Завантажуємо збережені дані змінних з енергонезалежної пам'яті
  powerOutageCount = preferences.getUInt("powerOutageCnt");
  currentTZ = preferences.getString("tz-rule", "EEST-2");
  powerOffTimestamp = preferences.getUInt("pwrOffTmstmp");
  powerOnTimestamp = preferences.getUInt("lastOnTmstmp"); // Час останньої появи світла (не скидається при перезапуску)
  lastOutageDetect = preferences.getBool("lastUotDetect");
  configConfirmed = preferences.getBool("cfgOk", false);

  Serial.println("Дані з preferences завантажено.");

  WiFi.mode(WIFI_STA); // Перемикаємось на стандартний режим Клієнта

  //Під'єднуємось до WiFi
  WiFi.begin(ssid.c_str(), password.c_str());

  Serial.print("Під'єднання до WiFi: ");

  for (uint8_t wifi_attempts = 0; WiFi.status() != WL_CONNECTED && wifi_attempts <= 50; wifi_attempts++) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();

  if(WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi connection error!");
    if (configConfirmed) {
      Serial.println("Конфігурація робоча, продовжуємо моніторинг. Спроби під'єднання до WiFi тривають (роутер міг ще не завантажитись)");
    }
  } else {
    Serial.println("WiFi Connected!");
  }

  // Якщо є WiFi то синхронізуємо час з NTP
  configTime(0, 0, ntp1, ntp2, ntp3);
  applyTimezone(currentTZ);

  Serial.print("Синхронізація часу: ");

  // Чекаємо синхронізацію тільки якщо є WiFi (без WiFi час синхронізується пізніше в loop)
  for (uint8_t attempts = 0; WiFi.status() == WL_CONNECTED && !timeSynced() && attempts < 10; attempts++) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();

  if (!timeSynced()) {
    Serial.println("Час НЕ синхронізовано! Час подій буде уточнено після синхронізації");
  } else  {
    Serial.println("Час синхронізовано!");
  }

  client.setInsecure();
  client.setTimeout(2); // Зменшуємо Timeout на відправку повідомлень, щоб не переповнювати Watchdog

  powerStatus = readPowerLevel() >= powerOnLevel; // Початковий стан живлення (далі в loop стан фільтрується)

  // Якщо було замічено вимкнення електроенергії але світло наявне(Вірогідно акумулятор розрядився)
  if (lastOutageDetect && powerStatus) {
    messageFlag = false;
    powerOnTime = 0; // Світло з'явилось приблизно в момент запуску пристрою
    onInThisBoot = true;
    onTimePending = !timeSynced(); // Якщо час ще не синхронізовано - уточнимо пізніше
    powerOnTimestamp = onTimePending ? 0 : millisToTimestamp(powerOnTime);
    preferences.putUInt("lastOnTmstmp", powerOnTimestamp);
    powerOnFormattedTime = formatTimestamp(powerOnTimestamp, false);

    String message = "🟢 <b>СВІТЛО З'ЯВИЛОСЯ</b>\n\n"
      "🕐 Час відновлення: " + eventTime(powerOnTime, false) + "\n"
      "⏱ Тривалість відключення: " + durationSince(powerOffTimestamp, powerOnTime) + "\n"
      "⚠️ Заряд акумулятора був критичний та пристрій вимкнувся\n"
      "🔌 Живлення від мережі відновлено";

    lastOutageDetect = false;
    preferences.putBool("lastUotDetect", lastOutageDetect);

    if (sendToAll(message)) {
      Serial.println("Повідомлення про відновлення надіслано");
      if (!configConfirmed) {
        configConfirmed = true;
        preferences.putBool("cfgOk", configConfirmed); // Конфігурація робоча
      }
    } else if (!configConfirmed) {
      Serial.println("Повідомлення НЕ надіслано, нова конфігурація ще не перевірена!!!");
      launchWebServer(); // Запускаємо WEB Server для конфігураціїї (ймовірно дані було введено НЕВІРНО)
    } else {
      queueMessage(message); // Надішлемо як тільки з'явиться інтернет
      Serial.println("Повідомлення про відновлення НЕ надіслано, додано в чергу");
    }
  } else {
    String startMessage = "⚡ <b>Light Watcher активовано</b>\n\n"
      "🕐 Час запуску: " + eventTime(0, false) + "\n"
      "💡 Електромережа: ";
    if (powerStatus) {
      startMessage += "<b>ПРИСУТНЯ</b> ✅";
      if (powerOnTimestamp > 1700000000) {
        powerOnFormattedTime = formatTimestamp(powerOnTimestamp, false); // Час появи світла зі збереженого (перезапуск при наявному світлі)
      }
    } else {
      powerOffTime = millis();
      messageFlag = true;
      if (lastOutageDetect) {
        // Пристрій перезапустився під час відключення - беремо збережений час відключення
        offInThisBoot = false;
        powerOffFormattedTime = formatTimestamp(powerOffTimestamp, false);
      } else {
        // Світла не було вже при запуску - рахуємо відключення від моменту запуску
        offInThisBoot = true;
        powerOffTime = 0;
        offTimePending = !timeSynced();
        powerOffTimestamp = offTimePending ? 0 : millisToTimestamp(powerOffTime);
        powerOffFormattedTime = formatTimestamp(powerOffTimestamp, false);
      }
      startMessage += "<b>ВІДСУТНЯ</b> ⚠️\n"
        "⚠️ Пристрій запущено на резервному живленні";
    }

    if (WiFi.status() == WL_CONNECTED && bot.sendMessage(chatId, resolveTimes(startMessage), "HTML")) {
      Serial.println("Стартове повідомлення надіслано :)");
      if (!configConfirmed) {
        configConfirmed = true;
        preferences.putBool("cfgOk", configConfirmed); // Конфігурація робоча, далі в режим налаштування через помилку відправки не йдемо
      }
    } else if (!configConfirmed) {
      // Нова конфігурація ще жодного разу не спрацювала - ймовірно дані введено НЕВІРНО
      Serial.println("Стартове повідомлення НЕ надіслано, введена НЕ правильна інформація!!!");
      launchWebServer(); // Запускаємо WEB Server для конфігураціїї (ймовірно дані Telegram API було введено НЕВІРНО)
    } else {
      // Конфігурація вже працювала раніше - отже роутер або інтернет ще не піднявся. Режим налаштування НЕ запускаємо
      queueMessage(startMessage); // Надішлемо як тільки з'явиться WiFi та інтернет
      Serial.println("Стартове повідомлення НЕ надіслано, додано в чергу. Моніторинг продовжується");
    }
  }

  // Щоб бот не відповідав на всі попередні повідомлення, чистимо чергу
  if (bot.getUpdates(-1) > 0) {
    bot.last_message_received = bot.messages[0].update_id;
  }
}

// Головна функція у якій код виконується постійно
void loop() {
  checkWiFi(); // Перевіряємо WiFi з'єднання

  // Обслуговуємо точку доступу для переналаштування, якщо вона запущена
  if (setupAPActive) {
    dnsServer.processNextRequest();
    server.handleClient();
  }
  fixEventTimes(); // Уточнюємо час подій, які сталися до синхронізації часу
  static uint32_t lastMainTime;

  // Викликаємо основну функцію моніторингу та обробки повідомлень по таймеру
  if (millis() - lastMainTime >= 10) {
    lastMainTime = millis(); 
    mainLogic(); // Основна функція моніторингу та обробки повідомлень
  }
}

/*
ІСТОРІЯ ВЕРСІЙ:
v1.0 (25.01.2026) - Базовий функціонал.
v1.5 (13.02.2026) - WEB Інтерфейс, функція відкладених повідомлень.
v1.6 (20.10.2026) - змінено дизайн WEB Інтерфейса, оптимізація, покращення debug у Serial. (Update developed by Noctyon)
v1.7 (01.01.2027) - стабільна робота після відключень (очікування роутера, черга повідомлень), фільтр детекції, правильний час подій, "Світло було", гілки груп.

v1.7
Нові функції:
- [NEW] У повідомленні про відключення пишеться скільки часу світло було ("Світло було: X"), час появи світла зберігається і не скидається при перезапуску.
- [NEW] Поле ID гілки (топіка) групи у WEB інтерфейсі, повідомлення надсилаються у вказану гілку.
- [NEW] Підказка, що ID групи пишеться з мінусом.
- [NEW] Порожні поля Group ID та Thread ID видаляють старі значення з пам'яті при переналаштуванні.

WiFi та налаштування:
- [NEW] Якщо після запуску WiFi не під'єднався за 5 хв (замінили роутер або пароль), запускається точка доступу для переналаштування. Далі пристрій по черзі 5 хв роздає точку доступу і 5 хв шукає роутер, доки не під'єднається або його не переналаштують. Поки до точки доступу під'єднаний телефон, вона не вимикається. Моніторинг світла працює весь час.
- [FIX] Пароль WiFi необов'язковий: порожнє поле видаляє старий пароль з пам'яті, пристрій під'єднується до відкритої мережі. Раніше порожній пароль давав "Error: Missing data", а відкриті мережі не підтримувались.
- [FIX] Якщо конфігурація вже працювала, пристрій не йде у режим налаштування, коли роутер ще вантажиться.
- [FIX] Спроби під'єднання до WiFi кожні 15 сек перші 10 хв після втрати мережі, далі кожні 60 сек.
- [FIX] Повідомлення, які не вдалося надіслати (немає WiFi або інтернету), стають у чергу і надсилаються пізніше.
- [FIX] Якщо при збереженні не заповнено назву мережі, показується зрозуміла сторінка помилки замість "Error: Missing data".
- [FIX] Нечисловий або нульовий ID гілки ігнорується (повідомлення йде в групу без гілки).

Детекція світла:
- [FIX] Фільтр детекції світла: середнє з 8 вимірювань, гістерезис (3000/2500) і підтвердження стану 0.5 сек. Прибирає подвійні повідомлення від імпульсів блоків живлення.
- [FIX] Поки підтверджується зміна світла, бот не опитує Telegram, щоб повідомлення про світло йшло без затримки.

Час:
- [FIX] Якщо подія сталася до синхронізації часу (роутер лежить), у повідомленні буде реальний час замість "??:??": час уточнюється після синхронізації.
- [FIX] Тривалість відключення правильна після перезапуску пристрою (рахується від збереженого часу відключення).
- [FIX] Повторний запит до NTP, якщо час не синхронізовано, а WiFi вже є.
- [FIX] Отримання часу більше не блокує роботу на 5 сек, коли час не синхронізовано.
- [FIX] Неініціалізований лічильник при синхронізації часу.

Бот:
- [FIX] Після перезапуску бот не виконує повторно старі команди (/restart, /clear_data).
- [FIX] Відповідь на /restart та /clear_data надсилається до перезапуску.
- [FIX] Бот не намагається надіслати порожню відповідь (блокувало роботу до 8 сек на кожне повідомлення в групі).
- [NEW] У /help додано публічний запит "Світло є чи нема?".


TO DO:
- Додати можливість кастомізації
*/