// Cloud-only surfaces reuse dedicated blue roles without changing other product regions.
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.drawable.GradientDrawable;

final class MaiCloudColors {
    private MaiCloudColors() { }
    static int page() { return MaiChatTheme.isDark() ? 0xff0d1d2a : 0xffeef8ff; }
    static int card() { return MaiChatTheme.isDark() ? 0xff142c3d : 0xffffffff; }
    static int soft() { return MaiChatTheme.isDark() ? 0xff1d3d53 : 0xffdfeffb; }
    static int outline() { return MaiChatTheme.isDark() ? 0xff325268 : 0xffc9e2f4; }
    static int action() { return MaiChatTheme.isDark() ? MaiChatTypographyTokens.CLOUDACTION_DARK_COLOR : MaiChatTypographyTokens.CLOUDACTION_COLOR; }
    static int progress() { return MaiChatTheme.isDark() ? MaiChatTypographyTokens.CLOUDPROGRESS_DARK_COLOR : MaiChatTypographyTokens.CLOUDPROGRESS_COLOR; }
    static GradientDrawable surface(Context context, int fill, float radius) {
        GradientDrawable shape = MaiChatTheme.rounded(fill, MaiChatTheme.popupRadius(radius), context);
        shape.setStroke(MaiChatTheme.dp(context, 1), outline()); return shape;
    }
}
