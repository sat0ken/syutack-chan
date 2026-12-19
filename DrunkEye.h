// 酒タックチャン用のカスタム目パーツ
//
// M5Stack-Avatar 標準の顔 (Eye.cpp) と同じ「小さな丸い点の目」を描く。
// 標準の Eye との違い:
//   - 開眼率 (openRatio) に合わせて上まぶたを連続的に下ろす
//     (標準は 0 なら線、0 より大きければ全開の二値)。まばたきがなめらかになり、
//     開眼率を 1 未満で止めれば「とろん目」にもできる
//   - 表情ごとの形を持つ (標準は Doubt で何も変わらない)
//       Neutral : 丸い点
//       Happy   : 上に凸の弧 (^ ^)
//       Angry   : 内側が下がるように上を斜めに削る
//       Sad     : 外側が下がるように上を斜めに削る
//       Doubt   : 右目だけ半分閉じる (いぶかしげ)
//       Sleepy  : 閉じた横線 (うたた寝の Zzz 演出中)
// 色は primary/background だけを使う。

#ifndef DRUNK_EYE_H_
#define DRUNK_EYE_H_

#include <Eyes.hpp>

namespace m5avatar {

class DrunkEye : public BaseEye {
 public:
  // r: 目の半径 (標準の顔と同じ 8)
  DrunkEye(uint16_t r, bool is_left) : BaseEye(r * 2, r * 2, is_left) {}

  void draw(M5Canvas *canvas, BoundingRect rect, DrawContext *ctx) override {
    this->update(canvas, rect, ctx);
    const int16_t r = width_ / 2;
    const int16_t x = shifted_x_;
    const int16_t y = shifted_y_;

    if (open_ratio_ <= 0.02f || expression_ == Expression::Sleepy) {
      drawClosed(canvas, x, y, r);
      return;
    }

    switch (expression_) {
      case Expression::Happy: {
        // 丸から内側の丸と下半分を抜いて、上に凸の弧にする
        canvas->fillCircle(x, y, r + 1, primary_color_);
        canvas->fillCircle(x, y + 3, r - 2, background_color_);
        canvas->fillRect(x - r - 2, y + 1, r * 2 + 5, r + 3, background_color_);
        return;
      }
      case Expression::Angry:
      case Expression::Sad: {
        canvas->fillCircle(x, y, r, primary_color_);
        // Angry は内側(鼻側)、Sad は外側が深く削れる。
        // 右目(is_left_=false)は画面の左側にあるので、内側は x の大きい方
        const bool inner_is_right = !is_left_;
        const bool cut_right = (expression_ == Expression::Angry) == inner_is_right;
        const int16_t x0 = x - r - 1, x1 = x + r + 1, y0 = y - r - 1;
        const int16_t deep_x = cut_right ? x1 : x0;
        canvas->fillTriangle(x0, y0, x1, y0, deep_x, y,
                             background_color_);
        return;
      }
      case Expression::Doubt:
        // 右目(画面の左側)だけ半分閉じる
        canvas->fillCircle(x, y, r, primary_color_);
        drawLid(canvas, x, y, r, is_left_ ? open_ratio_ : open_ratio_ * 0.5f);
        return;
      default:
        canvas->fillCircle(x, y, r, primary_color_);
        drawLid(canvas, x, y, r, open_ratio_);
        return;
    }
  }

 private:
  void drawClosed(M5Canvas *canvas, int16_t x, int16_t y, int16_t r) {
    canvas->fillRect(x - r, y - 2, r * 2, 4, primary_color_);
  }

  // 開眼率が低いほど上から多く覆う
  void drawLid(M5Canvas *canvas, int16_t x, int16_t y, int16_t r,
               float ratio) {
    if (ratio >= 0.98f) return;
    if (ratio <= 0.15f) {
      // ほぼ閉じたら細い点ではなく閉じた線にする
      canvas->fillRect(x - r - 1, y - r - 1, r * 2 + 3, r * 2 + 3,
                       background_color_);
      drawClosed(canvas, x, y, r);
      return;
    }
    const int16_t lid_h = static_cast<int16_t>((1.0f - ratio) * r * 2);
    canvas->fillRect(x - r - 1, y - r - 1, r * 2 + 3, lid_h + 1,
                     background_color_);
  }
};

}  // namespace m5avatar

#endif  // DRUNK_EYE_H_
