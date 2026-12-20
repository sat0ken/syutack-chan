// 酒タックチャン
// いつもビールを飲んで酔っ払っている顔を表示し続けるスタックチャン
//
// 対象ハード: M5StackChan (スイッチサイエンス K151 / CoreS3 ベース)
// 必要ライブラリ: M5Stack_Avatar (v0.10.0系), StackChan-BSP, FastLED,
//                M5Unified, M5GFX (0.2.27 以上。K151 の LCD ドライバ変更に対応)
//
// 表現方針(詳細は実装プラン参照):
//   - 顔 : M5Stack-Avatar 標準の顔と同じ形 (小さな丸い点の目 + 横線の口) を、
//          濃いグレーの背景に水色で描く。色は setup() の ColorPalette で変えられる
//   - 目 : 自作 DrunkEye (DrunkEye.h)。たまにゆっくりまばたきする。
//          kRestEyeOpenRatio を 1 未満にすると、上まぶたが下りた「とろん目」になる
//   - 口・頬 : 自作 DrunkMouth (DrunkMouth.h) で横線の口 + 赤い頬 +
//              ビールジョッキ(🍺のカラー画像)を描画
//   - 表情 : 通常は Neutral、時々 Sleepy にしてライブラリ内蔵の Zzz
//            エフェクトを「うたた寝」演出として拝借する。
//            タッチへの返事では、セリフに合わせて Happy / Angry / Sad / Doubt に変わる
//   - ビール: ジョッキを口元へ持ち上げて傾け、一口ごとに中身を減らす。
//            飲み干したら「生おかわり！」と言って満タンに戻す。
//            声を出すのは最初の2杯だけで、その後は吹き出しだけになる
//   - 首 : 自作 DrunkHead (DrunkHead.h) で、飲む動作に合わせて上を向いたり
//          うなずいたりする
//   - 声 : 吹き出しのセリフを nonkiTTS で読み上げた音声 (Voices.h、
//          tools/make_voice_nonki.mjs で生成) を鳴らし、音量に合わせて口パクする。
//          起動時は「今日も元気だ！」「ビールがうまい！」とあいさつしてから
//          飲み始める。音声: nonkiTTS (声の名前は Voices.h の先頭に書いてある)
//   - 会話 : 頭のタッチセンサや画面に触ると返事をする(タッチで反応)。
//            頭をなでる(スワイプ)と喜び、頭をつつくと酔っ払いの一言、
//            顔(画面)をつつくとくすぐったがる。うたた寝中に触ると飛び起き、
//            立て続けに触ると「しつこいぞー」と言う。タッチへの返事は、
//            飲んでいるあいだの声の打ち止め(2杯まで)に関係なく声を出す
//   - 耳 : Nekomimi LED (NekomimiLed.h、Port B / GPIO 9) を、しゃべっている
//          声の音量に合わせたレベルメーターとして光らせる
//
// 呼吸によるゆらぎ・視線のランダムな揺らぎ(サッケード)はライブラリが
// 内部タスクで自動的に行っているので、ここでは自前実装しない。

#include <M5Unified.h>
#include <M5StackChan.h>
#include <Avatar.h>
#include <Eyes.hpp>
#include <Mouths.hpp>

#include "DrunkEye.h"
#include "DrunkHead.h"
#include "DrunkMouth.h"
#include "NekomimiLed.h"
#include "Voices.h"

using namespace m5avatar;

Avatar avatar;
NekomimiLed nekomimi;  // 耳の LED。声の音量に合わせて光らせる

// ---- まばたきステートマシン ----
// 平常時の開眼率。1.0 で丸い点の目。0.35 くらいにすると上まぶたが下りた
// 「とろん目」になる (DrunkEye が開眼率に合わせてまぶたを描く)
const float kRestEyeOpenRatio = 1.0f;

enum class BlinkPhase { RestingDroopy, Closing, Closed, Opening };
BlinkPhase blinkPhase = BlinkPhase::RestingDroopy;
unsigned long blinkPhaseStart = 0;
unsigned long nextBlinkAt = 0;

void updateBlink(unsigned long now) {
  switch (blinkPhase) {
    case BlinkPhase::RestingDroopy:
      avatar.setEyeOpenRatio(kRestEyeOpenRatio);
      if (now >= nextBlinkAt) {
        blinkPhase = BlinkPhase::Closing;
        blinkPhaseStart = now;
      }
      break;

    case BlinkPhase::Closing: {
      const unsigned long dur = 120;
      float t = min(1.0f, (now - blinkPhaseStart) / (float)dur);
      avatar.setEyeOpenRatio(kRestEyeOpenRatio * (1.0f - t));
      if (t >= 1.0f) {
        blinkPhase = BlinkPhase::Closed;
        blinkPhaseStart = now;
      }
      break;
    }

    case BlinkPhase::Closed:
      if (now - blinkPhaseStart >= 90) {
        blinkPhase = BlinkPhase::Opening;
        blinkPhaseStart = now;
      }
      break;

    case BlinkPhase::Opening: {
      const unsigned long dur = 150;
      float t = min(1.0f, (now - blinkPhaseStart) / (float)dur);
      avatar.setEyeOpenRatio(kRestEyeOpenRatio * t);
      if (t >= 1.0f) {
        blinkPhase = BlinkPhase::RestingDroopy;
        nextBlinkAt = now + random(2500, 5000);
      }
      break;
    }
  }
}

// ---- タッチへの返事の表情 ----
// 返事をしている間だけ表情を変え、しゃべり終わって少ししたら Neutral に戻す。
// その間はうたた寝を始めない。
bool replyExpressionActive = false;
unsigned long replyExpressionUntil = 0;

void updateReplyExpression(unsigned long now) {
  if (replyExpressionActive && now >= replyExpressionUntil) {
    avatar.setExpression(Expression::Neutral);
    replyExpressionActive = false;
  }
}

// ---- 時々うたた寝(Sleepy)してZzzエフェクトを出す ----
bool inSleepy = false;
unsigned long nextSleepyAt = 0;
unsigned long sleepyUntil = 0;

void updateSleepy(unsigned long now) {
  if (inSleepy) {
    if (now >= sleepyUntil) {
      avatar.setExpression(Expression::Neutral);
      inSleepy = false;
      nextSleepyAt = now + random(6000, 12000);
    }
  } else if (now >= nextSleepyAt && !replyExpressionActive) {
    avatar.setExpression(Expression::Sleepy);
    inSleepy = true;
    sleepyUntil = now + random(1200, 2200);
  }
}

// ---- 吹き出し & 声 ----
// say() に渡した文字列と同じセリフが Voices.h にあれば、吹き出しと一緒に
// その声を鳴らし、声の音量に合わせて口をパクパクさせる。
const float kMouthRestRatio = 0.0f;  // 普段は閉じた横線の口
const uint8_t kVoiceVolume = 180;     // スピーカーの音量 0-255

unsigned long speechClearAt = 0;           // 0 なら表示していない
const VoiceClip *playingVoice = nullptr;  // nullptr なら声を出していない
unsigned long voiceStartAt = 0;
bool voiceMuted = false;  // true なら吹き出しだけ出して声は出さない

bool isVoicePlaying() { return playingVoice != nullptr; }

// allowVoice が false なら吹き出しだけ出す。
// (Arduino の関数宣言の自動生成と相性が悪いので、デフォルト引数は使わない)
void speak(const char *text, unsigned long now, unsigned long durMs,
           bool allowVoice) {
  avatar.setSpeechText(text);

  playingVoice = nullptr;
  for (uint8_t i = 0; allowVoice && i < kNumVoiceClips; ++i) {
    if (strcmp(kVoiceClips[i].text, text) == 0) {
      playingVoice = &kVoiceClips[i];
      break;
    }
  }
  if (playingVoice != nullptr) {
    M5.Speaker.playRaw(playingVoice->pcm, playingVoice->samples,
                       kVoiceSampleRate, false, 1, 0, true);
    voiceStartAt = now;
    // しゃべり終わる前に吹き出しが消えないようにする
    unsigned long voiceMs = playingVoice->frames * kVoiceFrameMs;
    if (durMs < voiceMs + 300) durMs = voiceMs + 300;
  }

  speechClearAt = now + durMs;
}

// 飲みながらのひとり言。kVoicedMugs 杯を過ぎたら吹き出しだけにする
void say(const char *text, unsigned long now, unsigned long durMs) {
  speak(text, now, durMs, !voiceMuted);
}

// 話しかけられたときの返事。いつでも声を出す
void reply(const char *text, unsigned long now, unsigned long durMs) {
  speak(text, now, durMs, true);
}

void updateSpeech(unsigned long now) {
  if (playingVoice != nullptr) {
    unsigned long frame = (now - voiceStartAt) / kVoiceFrameMs;
    if (frame < playingVoice->frames) {
      float volume = playingVoice->env[frame] / 255.0f;
      avatar.setMouthOpenRatio(0.15f + 0.85f * volume);
      nekomimi.showVolume(volume);
    } else {
      avatar.setMouthOpenRatio(kMouthRestRatio);
      nekomimi.off();
      playingVoice = nullptr;
    }
  }

  if (speechClearAt != 0 && now >= speechClearAt) {
    avatar.setSpeechText("");
    speechClearAt = 0;
  }
}

// ---- ビールを飲む動作 ----
// 待つ -> ジョッキを口元へ持ち上げて傾ける -> 一口飲む(中身が減る) ->
// ジョッキを戻す -> 一言 を繰り返し、飲み干したら
// 「生おかわり！」 -> 満タンに戻る -> 「かんぱーい！」
// 1杯ごとに下のセリフを順番に言う。kVoicedMugs 杯ぶん言ったら、
// それ以降は声を出さずに吹き出しだけで言う。
const char *kSipPhrases[] = {"ぷはー", "ビール美味しい", "えだまめください",
                             "今日も飲むぞー", "酒が足りない"};
const uint8_t kNumSipPhrases = sizeof(kSipPhrases) / sizeof(kSipPhrases[0]);
// 1杯を何口で飲み干すか。セリフを言い切った次の一口で飲み干す
const int kSipsPerMug = kNumSipPhrases + 1;
const int kVoicedMugs = 2;  // 何杯目まで声を出すか

uint8_t nextSipPhrase = 0;  // 次に言う kSipPhrases の番号 (杯ごとに 0 に戻す)
int mugsFinished = 0;       // 「かんぱーい！」まで終わった杯数

enum class DrinkPhase { Idle, Lift, Sip, Lower, Emptied, Refill };
DrinkPhase drinkPhase = DrinkPhase::Idle;
unsigned long drinkPhaseStart = 0;
unsigned long idleWaitMs = 0;

float beerLevel = 1.0f;      // 中身の量 1.0=満タン 0.0=空
float sipStartLevel = 1.0f;  // 一口飲み始めたときの量
float drinkLift = 0.0f;      // 0.0=机の上 1.0=口元で傾けている

DrunkMouth *drunkMouth = nullptr;  // setup() で生成し、ジョッキの状態を渡す

// ---- 飲む動作に合わせた首の動き ----
// {yaw, pitch, 速さ, 次のキーまでの時間ms}。角度は 0.1° 単位 (DrunkHead.h 参照)。
// ジョッキは画面の右側 = スタックチャンから見て左手に持っている。
const int16_t kHeadRestPitch = 100;  // 普段はほんの少し上を向いておく
DrunkHead head(0, kHeadRestPitch);

const HeadKey kHeadRest[] = {{0, kHeadRestPitch, 300, 0}};
// ジョッキの方へ少し首をかしげながら持ち上げる
const HeadKey kHeadLift[] = {{80, 250, 350, 0}};
// 飲みながらゆっくり上を向いて、ジョッキをあおる
const HeadKey kHeadSip[] = {{40, 450, 200, 0}};
const HeadKey kHeadLower[] = {{0, kHeadRestPitch, 400, 0}};
// 「ぷはー」で一度あごを上げてから戻す
const HeadKey kHeadPuha[] = {{0, 250, 700, 300}, {0, kHeadRestPitch, 400, 0}};
// 「生おかわり！」で店員さんを探してきょろきょろする
const HeadKey kHeadLookAround[] = {{-200, 250, 450, 700},
                                   {200, 250, 450, 700},
                                   {0, kHeadRestPitch, 400, 0}};
// 「かんぱーい！」でジョッキを掲げるように上を向く
const HeadKey kHeadKanpai[] = {{0, 400, 800, 400}, {0, kHeadRestPitch, 400, 0}};

// 0-1 の進み具合をなめらかな加減速にする
float smooth01(float t) {
  if (t < 0.0f) t = 0.0f;
  if (t > 1.0f) t = 1.0f;
  return t * t * (3.0f - 2.0f * t);
}

void updateDrink(unsigned long now) {
  const unsigned long elapsed = now - drinkPhaseStart;
  // Arduino が自動生成する関数宣言は enum の定義より前に置かれるため、
  // enum を引数に取る関数は作れない。ラムダなら影響を受けない。
  auto enterDrinkPhase = [now](DrinkPhase phase) {
    drinkPhase = phase;
    drinkPhaseStart = now;
  };

  switch (drinkPhase) {
    case DrinkPhase::Idle:
      // しゃべっている途中で口を開けて飲み始めないようにする
      if (elapsed >= idleWaitMs && !isVoicePlaying()) {
        avatar.setMouthOpenRatio(0.7f);  // 飲むので口を開ける
        head.play(kHeadLift, now);
        enterDrinkPhase(DrinkPhase::Lift);
      }
      break;

    case DrinkPhase::Lift: {
      float t = elapsed / 700.0f;
      drinkLift = smooth01(t);
      if (t >= 1.0f) {
        sipStartLevel = beerLevel;
        head.play(kHeadSip, now);
        enterDrinkPhase(DrinkPhase::Sip);
      }
      break;
    }

    case DrinkPhase::Sip: {
      float t = elapsed / 1400.0f;
      float level = sipStartLevel - smooth01(t) / kSipsPerMug;
      beerLevel = level > 0.0f ? level : 0.0f;
      if (t >= 1.0f) {
        avatar.setMouthOpenRatio(kMouthRestRatio);
        head.play(kHeadLower, now);
        enterDrinkPhase(DrinkPhase::Lower);
      }
      break;
    }

    case DrinkPhase::Lower: {
      float t = elapsed / 700.0f;
      drinkLift = 1.0f - smooth01(t);
      if (t >= 1.0f) {
        drinkLift = 0.0f;
        if (beerLevel <= 0.01f) {
          beerLevel = 0.0f;
          say("生おかわり！", now, 2600);
          head.play(kHeadLookAround, now);
          enterDrinkPhase(DrinkPhase::Emptied);
        } else {
          if (nextSipPhrase < kNumSipPhrases) {
            say(kSipPhrases[nextSipPhrase], now, 1800);
            head.play(kHeadPuha, now);
          }
          ++nextSipPhrase;
          idleWaitMs = random(1200, 2600);
          enterDrinkPhase(DrinkPhase::Idle);
        }
      }
      break;
    }

    case DrinkPhase::Emptied:
      if (elapsed >= 2800 && !isVoicePlaying()) {
        enterDrinkPhase(DrinkPhase::Refill);
      }
      break;

    case DrinkPhase::Refill: {
      float t = elapsed / 1500.0f;
      beerLevel = smooth01(t);
      if (t >= 1.0f) {
        beerLevel = 1.0f;
        say("かんぱーい！", now, 1800);
        head.play(kHeadKanpai, now);
        ++mugsFinished;
        nextSipPhrase = 0;
        voiceMuted = mugsFinished >= kVoicedMugs;  // 次の杯から声を出さない
        idleWaitMs = random(2000, 3500);
        enterDrinkPhase(DrinkPhase::Idle);
      }
      break;
    }
  }

  if (drunkMouth != nullptr) drunkMouth->setBeer(beerLevel, drinkLift);
}

// ---- タッチで会話 ----
// 頭のタッチセンサ(前・中・後の3か所)と画面へのタッチを見て返事をする。
// 飲んでいる途中(ジョッキを持ち上げている間)に触られたら覚えておき、
// ジョッキを置いて手が空いたら返事をする。古いタッチは捨てる。
// 返事のセリフはどれも Voices.h に声がある (tools/phrases.json に登録済み)。
// セリフごとに、言っている間の表情を決めておく。
struct Reply {
  const char *text;
  Expression expression;
};
const Reply kTapReplies[] = {{"なあにー？", Expression::Doubt},
                             {"ひっく", Expression::Happy},
                             {"酔ってないよー", Expression::Angry},
                             {"一緒に飲もうよー", Expression::Happy},
                             {"もう一杯だけ！", Expression::Sad}};
const Reply kPatReplies[] = {{"えへへー", Expression::Happy},
                             {"きもちいいー", Expression::Happy},
                             {"もっとなでてー", Expression::Happy}};
const Reply kPokeReplies[] = {{"くすぐったいー", Expression::Happy},
                              {"ほっぺつつくなー", Expression::Angry}};
const uint8_t kNumTapReplies = sizeof(kTapReplies) / sizeof(kTapReplies[0]);
const uint8_t kNumPatReplies = sizeof(kPatReplies) / sizeof(kPatReplies[0]);
const uint8_t kNumPokeReplies = sizeof(kPokeReplies) / sizeof(kPokeReplies[0]);
const Reply kWokenReply = {"寝てないよー！", Expression::Doubt};  // 寝ぼけ顔
const Reply kAnnoyedReply = {"しつこいぞー", Expression::Angry};

const unsigned long kTouchKeepMs = 6000;     // これより古いタッチは捨てる
const unsigned long kPestWindowMs = 8000;    // この時間内に…
const uint8_t kPestCount = 4;                // …この回数触られたら怒る
const unsigned long kClickAfterSwipeMs = 800;  // なでた直後のタップは無視

// 頭をつつかれて「なあに？」と首をかしげる
const HeadKey kHeadTilt[] = {{-150, 200, 400, 900},
                             {0, kHeadRestPitch, 400, 0}};
// なでられて気持ちよさそうに首を左右に揺らす
const HeadKey kHeadNuzzle[] = {{90, 60, 300, 400},
                               {-90, 60, 300, 400},
                               {90, 60, 300, 400},
                               {0, kHeadRestPitch, 400, 0}};
// 顔をつつかれてのけぞる
const HeadKey kHeadDodge[] = {{0, 350, 700, 500}, {0, kHeadRestPitch, 400, 0}};
// うたた寝から飛び起きてきょろきょろする
const HeadKey kHeadStartled[] = {{0, 300, 800, 300},
                                 {-150, 200, 500, 450},
                                 {150, 200, 500, 450},
                                 {0, kHeadRestPitch, 400, 0}};
// しつこくされてそっぽを向く
const HeadKey kHeadTurnAway[] = {{-350, 50, 500, 1500},
                                 {0, kHeadRestPitch, 300, 0}};

enum class TouchKind { None, Tap, Pat, Poke };
TouchKind pendingTouch = TouchKind::None;
unsigned long pendingTouchAt = 0;
unsigned long lastSwipeAt = 0;
unsigned long pestTimes[kPestCount] = {};  // 最近触られた時刻 (古い順)

// n 個の中から、前回(*last)と違う番号を選ぶ (同じセリフが続かないように)。
// Arduino が自動生成する関数宣言は Reply の定義より前に置かれるため、
// Reply を引数に取らず番号だけを返す。
uint8_t pickIndex(uint8_t n, uint8_t *last) {
  uint8_t i = random(n);
  if (n > 1 && i == *last) i = (i + 1 + random(n - 1)) % n;
  *last = i;
  return i;
}

// センサを読んで、新しいタッチがあれば pendingTouch に覚える
void pollTouch(unsigned long now) {
  auto &ts = M5StackChan.TouchSensor;
  TouchKind kind = TouchKind::None;
  if (ts.wasSwiped()) {
    kind = TouchKind::Pat;
    lastSwipeAt = now;
  } else if (ts.wasClicked() && now - lastSwipeAt > kClickAfterSwipeMs) {
    // なでた指を離したときにもクリック扱いになるので、直後のものは無視する
    kind = TouchKind::Tap;
  } else if (M5.Touch.getDetail().wasPressed()) {
    kind = TouchKind::Poke;
  }
  if (kind == TouchKind::None) return;

  // なでるのはつつくより優先する(まだ返事していないタップを上書きする)
  if (pendingTouch == TouchKind::None || kind == TouchKind::Pat) {
    pendingTouch = kind;
    pendingTouchAt = now;
  }
  for (uint8_t i = 0; i + 1 < kPestCount; ++i) pestTimes[i] = pestTimes[i + 1];
  pestTimes[kPestCount - 1] = now;
}

void updateTouch(unsigned long now) {
  pollTouch(now);
  if (pendingTouch == TouchKind::None) return;
  if (now - pendingTouchAt > kTouchKeepMs) {
    pendingTouch = TouchKind::None;
    return;
  }
  // ジョッキを置いていて、しゃべっていないときだけ返事をする
  if (drinkPhase != DrinkPhase::Idle || isVoicePlaying()) return;

  const TouchKind kind = pendingTouch;
  pendingTouch = TouchKind::None;

  static uint8_t lastTap = 255, lastPat = 255, lastPoke = 255;
  const bool pestered = pestTimes[0] != 0 && now - pestTimes[0] < kPestWindowMs;

  const Reply *r;
  if (inSleepy) {
    // うたた寝中に触られたら飛び起きる
    inSleepy = false;
    nextSleepyAt = now + random(8000, 14000);
    r = &kWokenReply;
    head.play(kHeadStartled, now);
  } else if (pestered) {
    r = &kAnnoyedReply;
    head.play(kHeadTurnAway, now);
    memset(pestTimes, 0, sizeof(pestTimes));  // 怒ったらいったんリセット
  } else if (kind == TouchKind::Pat) {
    r = &kPatReplies[pickIndex(kNumPatReplies, &lastPat)];
    head.play(kHeadNuzzle, now);
  } else if (kind == TouchKind::Tap) {
    r = &kTapReplies[pickIndex(kNumTapReplies, &lastTap)];
    head.play(kHeadTilt, now);
  } else {
    r = &kPokeReplies[pickIndex(kNumPokeReplies, &lastPoke)];
    head.play(kHeadDodge, now);
  }

  // セリフに合わせて表情を変え、吹き出しが消えて少ししたら戻す
  reply(r->text, now, 1800);
  avatar.setExpression(r->expression);
  replyExpressionActive = true;
  replyExpressionUntil = speechClearAt + 600;

  // 返事のあとすぐ飲み始めないよう、次の一口までの待ち時間を延ばす
  drinkPhaseStart = now;
  idleWaitMs = random(2500, 4000);
}

// しゃべり終わるまで待つ(setup() での起動のあいさつ用)。
// 待っている間も、まばたき・口パク・首の動きは止めない。
void sayAndWait(const char *text) {
  say(text, millis(), 1500);
  while (isVoicePlaying()) {
    M5StackChan.update();
    unsigned long now = millis();
    updateBlink(now);
    updateSpeech(now);
    head.update(now);
    delay(20);
  }
}

void setup() {
  // M5.begin() に加えて、サーボ・RGB LED・タッチセンサ等の本体側を初期化する
  M5StackChan.begin();
  M5.Speaker.setVolume(kVoiceVolume);

  // 引数無しの avatar.init() は既定で1bit(モノクロ)モードになり、
  // ColorPalette の secondary 等を変えても実際の見た目は primary と
  // 同じ色にしかならない(Face.cpp / Eyes.cpp / Mouths.cpp で使用色が
  // colorDepth==1 かどうかで分岐しているのを確認済み)。
  // 頬を本当に赤く見せるため、16bitカラーで初期化する。
  avatar.init(16);

  // 顔の色。濃いグレーの背景に水色の目と口 (M5Stack-Avatar の標準の顔を
  // この配色にしたもの)。頬は secondary の赤で描く
  ColorPalette cp = avatar.getColorPalette();
  cp.set(COLOR_PRIMARY, M5.Lcd.color565(160, 225, 255));    // 目・口
  cp.set(COLOR_BACKGROUND, M5.Lcd.color565(64, 64, 64));    // 背景
  cp.set(COLOR_SECONDARY, M5.Lcd.color565(255, 90, 90));    // 頬
  avatar.setColorPalette(cp);

  // 吹き出しは日本語を使うので、日本語フォントを指定しておく
  avatar.setSpeechFont(&fonts::lgfxJapanGothicP_16);

  // 目・口を酔っ払い用のパーツに差し替える。大きさは標準の顔と同じ
  // (目の半径 8 / 口の幅 50-90・高さ 4-60)
  Face *face = avatar.getFace();
  face->setLeftEye(new DrunkEye(8, true));
  face->setRightEye(new DrunkEye(8, false));
  drunkMouth = new DrunkMouth(50, 90, 4, 60);
  face->setMouth(drunkMouth);

  // まばたきは自前のステートマシンで管理するので内蔵の自動まばたきは止める
  avatar.setIsAutoBlink(false);
  avatar.setEyeOpenRatio(kRestEyeOpenRatio);

  // 普段は口を閉じた横線にしておく
  avatar.setMouthOpenRatio(kMouthRestRatio);

  // バッテリーアイコンは非表示にして画面をすっきりさせる
  avatar.setBatteryIcon(false);

  // 耳の LED。動作確認をかねて一瞬だけ全部点けてから消す(サンプルと同じ)
  nekomimi.begin();
  nekomimi.showLevel(NekomimiLed::kLedsPerEar, NekomimiLed::kLedsPerEar);
  delay(500);
  nekomimi.off();

  avatar.setExpression(Expression::Neutral);

  unsigned long now = millis();
  nextBlinkAt = now + random(2500, 5000);
  drunkMouth->setBeer(beerLevel, drinkLift);
  head.play(kHeadRest, now);

  // 起動のあいさつ。言い終わってからメインループ(飲む動作)に入る。
  // 1つの吹き出しには収まらない長さなので、2つに分けて続けて言う。
  sayAndWait("今日も元気だ！");
  sayAndWait("ビールがうまい！");

  now = millis();
  nextSleepyAt = now + random(6000, 12000);
  idleWaitMs = random(1500, 3000);
  drinkPhaseStart = now;
}

void loop() {
  M5StackChan.update();

  unsigned long now = millis();
  updateBlink(now);
  updateTouch(now);  // 返事でうたた寝を解くので updateSleepy より先に呼ぶ
  updateReplyExpression(now);
  updateSleepy(now);
  updateDrink(now);
  updateSpeech(now);
  head.update(now);

  delay(20);
}
