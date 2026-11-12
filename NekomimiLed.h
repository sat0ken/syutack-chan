// 酒タックチャン用のネコミミ LED
//
// Nekomimi LED (https://github.com/washishi/nekomimi_led) は左右の耳に
// NeoPixel(WS2812)互換の RGB LED が9個ずつ、合計18個付いた基板。
// CoreS3 では Port B の出力端子 (GPIO 9) につなぐ。
//
// 作者のサンプル (m5stack-avatar-mic-nekomimi_led) と同じく FastLED で制御し、
// 音量に合わせたレベルメーターとして光らせる。各耳は両端(耳の付け根)から
// 中央(耳の先)に向かって 紫 -> 青 -> 緑 -> 黄 -> 赤 の順に点いていく。
//
// LED の並び
//   右耳: LED0 LED1  LED2  LED3  LED4  LED5  LED6  LED7  LED8
//   左耳: LED9 LED10 LED11 LED12 LED13 LED14 LED15 LED16 LED17

#ifndef NEKOMIMI_LED_H_
#define NEKOMIMI_LED_H_

#include <FastLED.h>

class NekomimiLed {
 public:
  static constexpr uint8_t kPin = 9;  // CoreS3 の Port B 出力
  static constexpr uint8_t kNumLeds = 18;
  static constexpr uint8_t kLedsPerEar = kNumLeds / 2;
  static constexpr uint8_t kBrightness = 10;  // 0-255 (サンプルと同じ)

 private:
  CRGB leds_[kNumLeds];
  int8_t shown_right_ = -1;  // 今点けているレベル (-1 は未表示)
  int8_t shown_left_ = -1;

  // レベル i 段目の色 (付け根側から)
  static CRGB levelColor(uint8_t i) {
    static const CRGB kTable[kLedsPerEar] = {
        CRGB::Purple,     CRGB::MediumPurple, CRGB::Blue,
        CRGB::Green,      CRGB::LimeGreen,    CRGB::Yellow,
        CRGB::DarkOrange, CRGB::OrangeRed,    CRGB::Red};
    return kTable[i];
  }

  void fillEar(uint8_t first, uint8_t level) {
    for (uint8_t i = 0; i < level; ++i) {
      leds_[first + i] = levelColor(i);
      leds_[first + kLedsPerEar - 1 - i] = levelColor(i);
    }
  }

 public:
  void begin() {
    // 1つ目の LED が正常に光らないことがあるため、先に LOW にしておく(サンプルより)
    pinMode(kPin, OUTPUT);
    digitalWrite(kPin, LOW);
    FastLED.addLeds<SK6812, kPin, GRB>(leds_, kNumLeds);
    FastLED.setBrightness(kBrightness);
  }

  // 左右の耳のレベル (0-9) を表示する。前回と同じなら何もしない
  void showLevel(int right, int left) {
    right = constrain(right, 0, kLedsPerEar);
    left = constrain(left, 0, kLedsPerEar);
    if (right == shown_right_ && left == shown_left_) return;

    fill_solid(leds_, kNumLeds, CRGB::Black);
    fillEar(0, right);
    fillEar(kLedsPerEar, left);
    FastLED.show();
    shown_right_ = right;
    shown_left_ = left;
  }

  // 音量 (0.0-1.0) を両耳のレベルメーターで表示する
  void showVolume(float volume) {
    int level = static_cast<int>(volume * kLedsPerEar + 0.5f);
    showLevel(level, level);
  }

  void off() { showLevel(0, 0); }
};

#endif  // NEKOMIMI_LED_H_
