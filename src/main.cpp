#include <Arduino.h>
#include <LiquidCrystal.h>

// --- ハードウェア設定 ---
// ピン定義 (ESP32-C3)
const int PIN_BUTTON = 4; // モールス入力ボタン (GND接続)
const int PIN_BUZZER = 5; // アクティブブザー

// LCD パラレル接続ピン (4-bit mode)
// ESP32-C3のStrapping Pin(8,9)やUART(20,21)を避けた配置
const int LCD_RS = 6;
const int LCD_EN = 7;
const int LCD_D4 = 9;
const int LCD_D5 = 10;
const int LCD_D6 = 20;
const int LCD_D7 = 21;

// LCDインスタンス作成
LiquidCrystal lcd(LCD_RS, LCD_EN, LCD_D4, LCD_D5, LCD_D6, LCD_D7);

// --- モールス信号設定 ---
// スピード設定 (中級向け)
const int DOT_TIME = 150; // 1短点の時間 (ms)。小さいほど速い。 (初級: 250)
// 入力判定の閾値
const unsigned long DOT_DURATION_LIMIT = DOT_TIME + 50; // これより短ければドット、長ければダッシュ
const unsigned long SUBMIT_DELAY = DOT_TIME * 5;        // 入力が途切れてから回答判定までの時間

// モールス信号データ構造
struct MorseChar {
    char character;
    const char* code;
};

// A-Z, 0-9 の定義
const MorseChar MORSE_TABLE[] = {
    {'A', ".-"},   {'B', "-..."}, {'C', "-.-."}, {'D', "-.."},  {'E', "."},
    {'F', "..-."}, {'G', "--."},  {'H', "...."}, {'I', ".."},   {'J', ".---"},
    {'K', "-.-"},  {'L', ".-.."}, {'M', "--"},   {'N', "-."},   {'O', "---"},
    {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."},  {'S', "..."},  {'T', "-"},
    {'U', "..-"},  {'V', "...-"}, {'W', ".--"},  {'X', "-..-"}, {'Y', "-.--"},
    {'Z', "--.."},
    {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"}, {'4', "....-"},
    {'5', "....."}, {'6', "-...."}, {'7', "--..."}, {'8', "---.."}, {'9', "----."}
};
const int TABLE_SIZE = sizeof(MORSE_TABLE) / sizeof(MORSE_TABLE[0]);

// --- グローバル変数 ---
int gameMode = 1;            // 1:1文字, 2:2文字, 3:1文字(隠し), 4:2文字(隠し)
int targetIndices[2];        // 現在の問題のインデックス (最大2文字)
String inputBuffer = "";     // ユーザーの入力バッファ
unsigned long pressStartTime = 0;
unsigned long lastInputTime = 0;
bool isPressing = false;
bool problemActive = false;

// --- 関数プロトタイプ ---
void nextQuestion();
void checkAnswer();
void updateDisplay();
void playTone(bool state);
void playMorseSequence(const char* code);
void playProblem();

void setup() {
    Serial.begin(115200);

    // ピン設定
    pinMode(PIN_BUTTON, INPUT_PULLUP);
    pinMode(PIN_BUZZER, OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);

    // LCD 初期化 (16文字, 2行)
    lcd.begin(16, 2);
    // パラレル接続のバックライトは通常配線で点灯させるため、ここでの制御は不要です

    // オープニング
    lcd.setCursor(0, 0);
    lcd.print("Morse Trainer");
    lcd.setCursor(0, 1);
    lcd.print("ESP32-C3 Ready");
    delay(2000);

    // モード選択
    lcd.clear();
    lcd.print("Select Mode");
    bool modeSelected = false;
    while (!modeSelected) {
        lcd.setCursor(0, 1);
        if (gameMode == 1)      lcd.print("1 Char  [Hold]  ");
        else if (gameMode == 2) lcd.print("2 Chars [Hold]  ");
        else if (gameMode == 3) lcd.print("1 Blind [Hold]  ");
        else                    lcd.print("2 Blind [Hold]  ");

        if (digitalRead(PIN_BUTTON) == LOW) {
            delay(50); // デバウンス
            unsigned long start = millis();
            while (digitalRead(PIN_BUTTON) == LOW); // 離すのを待つ
            
            if (millis() - start > 500) { // 長押しで決定
                modeSelected = true;
            } else { // 短押しで切り替え
                gameMode++;
                if (gameMode > 4) gameMode = 1;
                playTone(true); delay(100); playTone(false);
            }
        }
    }

    // 乱数初期化
    randomSeed(analogRead(0));

    // 最初の問題
    nextQuestion();
}

void loop() {
    int btnState = digitalRead(PIN_BUTTON);
    unsigned long currentTime = millis();

    // --- ボタン入力処理 ---
    if (btnState == LOW) { // ボタンが押されている (LOW active)
        if (!isPressing) {
            // 押し始め
            isPressing = true;
            pressStartTime = currentTime;
            playTone(true); // 音を鳴らす
        }
    } else { // ボタンが離されている
        if (isPressing) {
            // 離した瞬間
            isPressing = false;
            playTone(false); // 音を止める
            
            unsigned long duration = currentTime - pressStartTime;
            lastInputTime = currentTime; // 最後の入力時刻を更新

            // チャタリング防止 (あまりに短いクリックは無視)
            if (duration > 20) {
                if (duration < DOT_DURATION_LIMIT) {
                    inputBuffer += ".";
                } else {
                    inputBuffer += "-";
                }
                updateDisplay(); // 画面更新
            }
        }
    }

    // --- タイムアウト判定 (回答提出) ---
    // 入力があり、かつ最後の入力から一定時間経過したら判定へ
    if (inputBuffer.length() > 0 && !isPressing && (currentTime - lastInputTime > SUBMIT_DELAY)) {
        checkAnswer();
    }
}

// 新しい問題を生成
void nextQuestion() {
    int count = (gameMode > 2) ? (gameMode - 2) : gameMode; // モード3,4は1,2文字扱い
    for (int i = 0; i < count; i++) {
        targetIndices[i] = random(TABLE_SIZE);
    }
    inputBuffer = "";
    problemActive = true;
    
    updateDisplay();

    playProblem();
    lastInputTime = millis(); // タイマーリセット
}

// 画面表示の更新
void updateDisplay() {
    lcd.clear();
    // 1行目: 問題の文字と正解コード (2文字対応)
    lcd.setCursor(0, 0);
    
    int count = (gameMode > 2) ? (gameMode - 2) : gameMode;
    bool isBlind = (gameMode > 2);

    for (int i = 0; i < count; i++) {
        if (isBlind) {
            lcd.print("?");
        } else {
            lcd.print(MORSE_TABLE[targetIndices[i]].character);
            lcd.print(" ");
            lcd.print(MORSE_TABLE[targetIndices[i]].code);
        }
        
        if (i < count - 1) {
            lcd.print(" ");
        }
    }

    // 2行目: ユーザー入力
    lcd.setCursor(2, 1);
    lcd.print(inputBuffer);
}

// 正誤判定
void checkAnswer() {
    String correctCode = "";
    int count = (gameMode > 2) ? (gameMode - 2) : gameMode;
    for (int i = 0; i < count; i++) {
        correctCode += String(MORSE_TABLE[targetIndices[i]].code);
    }
    
    lcd.setCursor(0, 1); // 2行目を書き換え
    lcd.print("                "); // クリア
    lcd.setCursor(0, 1);

    if (inputBuffer == correctCode) {
        // ブラインドモードの場合、正解したら答えを表示してあげる
        if (gameMode > 2) {
            lcd.setCursor(0, 0);
            for (int i = 0; i < count; i++) {
                lcd.print(MORSE_TABLE[targetIndices[i]].character);
                lcd.print(" ");
                lcd.print(MORSE_TABLE[targetIndices[i]].code);
                if (i < count - 1) lcd.print(" ");
            }
        }

        // 正解
        // 正解音 (ピロリ)
        playTone(true); delay(100); playTone(false); delay(50);
        playTone(true); delay(200); playTone(false);
        delay(700);
        nextQuestion(); // 次の問題へ
    } else {
        // 間違い
        lcd.print("Wrong!");
        // 不正解音 (ブー)
        playTone(true); delay(500); playTone(false);
        delay(700);
        
        // 間違いの場合は同じ問題を再試行
        inputBuffer = "";
        updateDisplay();
        // 正解のモールス信号を再生
        playProblem();

    }
}

// ブザー制御
void playTone(bool state) {
    // アクティブブザーはPWM(tone関数)ではなく、HIGH/LOWで制御します
    digitalWrite(PIN_BUZZER, state ? HIGH : LOW);
}

// モールス信号再生
void playMorseSequence(const char* code) {
    delay(200); // 再生前の間

    while (*code) {
        playTone(true);
        delay(*code == '.' ? DOT_TIME : DOT_TIME * 3);
        playTone(false);
        
        code++;
        // 次の記号がある場合は間隔を空ける
        if (*code) delay(DOT_TIME);
    }
}

// 現在の問題を再生（文字間隔対応）
void playProblem() {
    int count = (gameMode > 2) ? (gameMode - 2) : gameMode;
    for (int i = 0; i < count; i++) {
        playMorseSequence(MORSE_TABLE[targetIndices[i]].code);
        // 文字間の間隔（次の文字がある場合）
        if (i < count - 1) delay(DOT_TIME * 3);
    }
}