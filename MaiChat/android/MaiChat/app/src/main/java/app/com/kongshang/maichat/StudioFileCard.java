package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.Layout;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;
import java.util.ArrayList;

// One disclosure owns the title, path and code. Only completed edits get an
// action icon; accessibility retains the action even when the label is hidden.
final class StudioFileCard extends LinearLayout {
    private final boolean dark = MaiChatTheme.isDark();
    private final int green = dark ? 0xff70db95 : 0xff147437;
    private final int red = dark ? 0xffff9496 : 0xffbd252c;
    private final int muted = dark ? 0xffbbc6da : 0xff58687e;
    private final int edge = dark ? 0xff414b5f : 0xffd2dcea;

    StudioFileCard(Context context, StudioCommentary.Paragraph step, boolean open,
                   boolean readable, Runnable toggle) {
        super(context);
        setOrientation(VERTICAL);
        GradientDrawable frame = MaiChatTheme.rounded(dark ? 0xff191e29 : 0xffffffff,10,context);
        frame.setStroke(dp(1),edge);
        setBackground(frame);
        setClipToOutline(true);
        setPadding(dp(1),dp(1),dp(1),dp(1));
        StudioFileChange file = step.tool.file;
        boolean done = "completed".equals(step.tool.phase);
        String result = done ? file.label() : ConversationToolStatus.label(step.tool.phase);
        LinearLayout header = new LinearLayout(context);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setMinimumHeight(dp(48));
        header.setPadding(dp(9),dp(4),dp(8),dp(4));
        GradientDrawable top = MaiChatTheme.rounded(dark ? 0xff232a38 : 0xfff3f7fc,9,context);
        if (open) {
            int r=dp(9);
            top.setCornerRadii(new float[]{r,r,r,r,0,0,0,0});
        }
        header.setBackground(top);
        header.setOnClickListener(v -> toggle.run());
        header.setFocusable(true);
        header.addView(new Glyph("file"),dp(18),dp(18));
        TextView name = MaiChatTheme.text(context,file.name(),MaiChatTypographyTokens.Role.DETAIL,MaiChatTheme.TEXT);
        name.setPadding(dp(6),0,dp(6),0);
        name.setTypeface(name.getTypeface(),Typeface.BOLD);
        name.setSingleLine();
        name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        // Measure the fixed controls before the name. Short names keep their
        // badge adjacent, long names yield to counts and the chevron.
        LinearLayout summary = new LinearLayout(context);
        summary.setGravity(Gravity.CENTER_VERTICAL);
        summary.addView(name,new LayoutParams(-2,-2,1));
        if (done) {
            View badge = new Glyph(file.action);
            badge.setTag("studio-action-"+file.action);
            summary.addView(badge,dp(21),dp(21));
        } else summary.addView(label(result,red));
        if (done && file.action.equals("update")) {
            summary.addView(count("+"+file.additions, green));
            summary.addView(count("−"+file.deletions, red));
            result += "，+"+file.additions+" −"+file.deletions;
        }
        header.setContentDescription(file.name()+"，"+result+(open ? "，已展开" : "，已收起"));
        LinearLayout slot = new LinearLayout(context);
        slot.addView(summary,-2,-2);
        header.addView(slot,new LayoutParams(0,-2,1));
        header.addView(new Glyph(open ? "down" : "right"),dp(18),dp(18));
        addView(header,-1,-2);
        if (!open) return;
        TextView path = label(file.oldPath.isEmpty() ? file.path : file.oldPath+" → "+file.path, muted);
        // A one-pixel rule separates the header and path inside the frame.
        android.graphics.drawable.LayerDrawable divider = new android.graphics.drawable.LayerDrawable(
            new android.graphics.drawable.Drawable[]{new android.graphics.drawable.ColorDrawable(edge)});
        divider.setLayerHeight(0,1);
        divider.setLayerGravity(0,Gravity.TOP|Gravity.FILL_HORIZONTAL);
        path.setBackground(divider);
        addView(path);
        if (!done) return;
        StudioToolDetail.Result detail = step.received;
        if (detail == null || detail.content == null) {
            addView(label(!readable ? "详情暂不可用" : step.reading ? "正在读取文件详情…" :
                "详情暂不可用，重新展开可重试", muted));
            return;
        }
        CodeRows body = new CodeRows(file,detail.content);
        if (body.rows.isEmpty()) addView(label(file.patch() ? "无正文变更" : "空文件",muted));
        else addView(body,-1,-2);
        if (detail.truncated) addView(label("内容已截断",muted));
    }

    // The gutter and change bands use the actual text layout. Neither the
    // numbers nor the patch markers are part of the selectable source.
    private final class CodeRows extends LinearLayout {
        final ArrayList<Line> rows = new ArrayList<>();
        final TextView code;
        final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        final boolean patch;
        final int column, inset;

        CodeRows(StudioFileChange file,String content) {
            super(StudioFileCard.this.getContext());
            patch=file.patch();
            StringBuilder text=new StringBuilder();
            file.render(content,(old,current,sign,line) -> {
                if (!rows.isEmpty()) text.append('\n');
                rows.add(new Line(old,current,sign));
                text.append(line);
            });
            code=MaiChatTheme.text(getContext(),"",MaiChatTypographyTokens.Role.DETAIL,MaiChatTheme.TEXT);
            code.setTag("studio-code");
            code.setTypeface(Typeface.MONOSPACE);
            code.setTextIsSelectable(true);
            code.setHorizontallyScrolling(true);
            code.setPadding(0,dp(6),dp(8),dp(7));
            code.setLineSpacing(dp(3),1);
            code.setText(patch ? text.toString() : content);
            paint.setTypeface(Typeface.MONOSPACE);
            paint.setTextSize(code.getTextSize() * .86f);
            int digits=2;
            for (Line row:rows) digits=Math.max(digits,Math.max(row.old.length(),row.current.length()));
            column=dp(12)+Math.round(paint.measureText("0")*digits);
            inset=patch ? 2*column+dp(19) : column+dp(8);
            setWillNotDraw(false);
            addView(new Space(getContext()),inset,1);
            HorizontalScrollView scroll=new HorizontalScrollView(getContext());
            scroll.setTag("studio-source");
            scroll.setFillViewport(true);
            scroll.addView(code,-2,-2);
            addView(scroll,new LayoutParams(0,-2,1));
        }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            Layout layout=code.getLayout();
            if (layout==null) return;
            int end=patch ? 2*column : column;
            paint.setColor(dark ? 0xff222a39 : 0xfff6f8fc);
            canvas.drawRect(0,0,end,getHeight(),paint);
            int pad=code.getTotalPaddingTop();
            android.graphics.Rect clip=canvas.getClipBounds();
            int last=Math.min(rows.size(),layout.getLineForVertical(clip.bottom-pad)+1);
            for (int i=layout.getLineForVertical(clip.top-pad);i<last;i++) {
                Line row=rows.get(i);
                int baseline=pad+layout.getLineBaseline(i);
                if (row.sign!=' ') {
                    boolean plus=row.sign=='+';
                    paint.setColor(plus ? (dark ? 0xff183b29 : 0xffdcf8e4) : (dark ? 0xff4f252a : 0xffffe4e6));
                    canvas.drawRect(0,pad+layout.getLineTop(i),getWidth(),pad+layout.getLineBottom(i),paint);
                    paint.setColor(plus ? green : red);
                    paint.setTextAlign(Paint.Align.LEFT);
                    canvas.drawText(plus ? "+" : "−",end+dp(5),baseline,paint);
                }
                paint.setColor(muted);
                paint.setTextAlign(Paint.Align.RIGHT);
                if (patch) canvas.drawText(row.old,column-dp(6),baseline,paint);
                canvas.drawText(row.current,end-dp(6),baseline,paint);
            }
            paint.setColor(edge);
            for (int x=column;x<=end;x+=column) canvas.drawRect(x-1,0,x,getHeight(),paint);
            canvas.drawRect(0,0,getWidth(),1,paint);
        }
    }

    private static final class Line {
        final String old,current;
        final char sign;
        Line(long before,long after,char sign) {
            old=before==0 ? "" : Long.toString(before);
            current=after==0 ? "" : Long.toString(after);
            this.sign=sign;
        }
    }

    // Vector marks avoid emoji substitutions across Android versions.
    private final class Glyph extends View {
        final Paint pen=new Paint(Paint.ANTI_ALIAS_FLAG);
        final Path path=new Path();
        final boolean badge;
        final int ink;
        Glyph(String kind) {
            super(StudioFileCard.this.getContext());
            int color=muted;
            badge=!"file".equals(kind) && !"down".equals(kind) && !"right".equals(kind);
            switch (kind) {
                case "file":
                    path.moveTo(4,2); path.lineTo(13,2); path.lineTo(18,7); path.lineTo(18,20); path.lineTo(4,20); path.close();
                    path.moveTo(13,2); path.lineTo(13,7); path.lineTo(18,7);
                    path.moveTo(9,11); path.lineTo(7,13); path.lineTo(9,15);
                    path.moveTo(13,11); path.lineTo(15,13); path.lineTo(13,15); break;
                case "down": path.moveTo(6,9); path.lineTo(11,14); path.lineTo(16,9); break;
                case "right": path.moveTo(9,6); path.lineTo(14,11); path.lineTo(9,16); break;
                case "update":
                    color=dark ? 0xff84bcff : 0xff106dcc;
                    path.moveTo(5,17); path.lineTo(6,13); path.lineTo(14,5); path.quadTo(15,4,16,5);
                    path.lineTo(17,6); path.quadTo(18,7,17,8); path.lineTo(9,16); path.close();
                    path.moveTo(12,7); path.lineTo(15,10); break;
                case "rename":
                    color=dark ? 0xffc3a5ff : 0xff7846c7;
                    path.moveTo(5,11); path.lineTo(17,11); path.moveTo(12,6); path.lineTo(17,11); path.lineTo(12,16); break;
                default:
                    boolean add="add".equals(kind);
                    color=add ? green : red;
                    path.moveTo(5,11); path.lineTo(17,11);
                    if (add) { path.moveTo(11,5); path.lineTo(11,17); }
            }
            ink=color;
            pen.setStrokeCap(Paint.Cap.ROUND);
            pen.setStrokeJoin(Paint.Join.ROUND);
            pen.setStrokeWidth(badge ? 2 : 1.7f);
        }
        @Override protected void onDraw(Canvas canvas) {
            canvas.scale(getWidth()/22f,getHeight()/22f);
            if (badge) {
                pen.setColor(ink);
                pen.setAlpha(dark ? 45 : 26);
                pen.setStyle(Paint.Style.FILL);
                canvas.drawRoundRect(0,0,22,22,5,5,pen);
            }
            pen.setColor(ink);
            pen.setStyle(Paint.Style.STROKE);
            canvas.drawPath(path,pen);
        }
    }

    private int dp(int size) { return MaiChatTheme.dp(getContext(),size); }

    private TextView count(String text,int color) {
        TextView label=MaiChatTheme.text(getContext(),text,MaiChatTypographyTokens.Role.METADATA,color);
        label.setTypeface(Typeface.MONOSPACE,Typeface.BOLD);
        label.setSingleLine();
        label.setPadding(dp(6),0,0,0);
        return label;
    }

    private TextView label(String text,int color) {
        TextView label=MaiChatTheme.text(getContext(),text,MaiChatTypographyTokens.Role.METADATA,color);
        label.setPadding(dp(10),dp(7),dp(10),dp(7));
        return label;
    }
}
