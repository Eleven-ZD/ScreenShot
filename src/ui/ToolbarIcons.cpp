#include "ui/ToolbarIcons.h"
#include "ui/AnnotationToolbar.h"

#include <initializer_list>

namespace screenshot {

void DrawToolbarIcon(ID2D1RenderTarget& target, ID2D1Brush& ink, ID2D1StrokeStyle* stroke,
                     std::optional<EditorAction> action, D2D1_POINT_2F origin, float scale) {
    const auto pt = [=](float x, float y) { return D2D1::Point2F(origin.x + x * scale, origin.y + y * scale); };
    const float lineWidth = 1.45f * scale;
    const auto path = [&](std::initializer_list<D2D1_POINT_2F> points) {
        for (auto end = points.begin() + 1; end != points.end(); ++end) {
            target.DrawLine(*(end - 1), *end, &ink, lineWidth, stroke);
        }
    };
    const auto rect = [&](float x, float y, float w, float h, bool filled = false) {
        const auto start = pt(x, y);
        const auto end = pt(x + w, y + h);
        const auto box = D2D1::RectF(start.x, start.y, end.x, end.y);
        if (filled) target.FillRectangle(box, &ink);
        else target.DrawRectangle(box, &ink, lineWidth);
    };
    const auto circle = [&](float x, float y, float rx, float ry, bool filled = false) {
        const auto shape = D2D1::Ellipse(pt(x, y), rx * scale, ry * scale);
        if (filled) target.FillEllipse(shape, &ink);
        else target.DrawEllipse(shape, &ink, lineWidth);
    };
    if (!action) {
        for (float x : {4.f, 9.f, 14.f}) circle(x, 9, 1.25f, 1.25f, true);
        return;
    }
    switch (*action) {
    case EditorAction::Select:
        path({pt(7, 2), pt(2, 2), pt(2, 7)});
        path({pt(11, 2), pt(16, 2), pt(16, 7)});
        path({pt(2, 11), pt(2, 16), pt(7, 16)});
        path({pt(11, 16), pt(16, 16), pt(16, 11)});
        break;
    case EditorAction::Rectangle: rect(2, 3, 14, 12); break;
    case EditorAction::Ellipse: circle(9, 9, 7, 6); break;
    case EditorAction::Arrow:
        path({pt(3, 15), pt(15, 3), pt(9, 3)});
        path({pt(15, 3), pt(15, 9)});
        break;
    case EditorAction::Pen:
    case EditorAction::Highlighter:
        path({pt(3, 15), pt(4, 11), pt(12.5f, 2.5f), pt(15.5f, 5.5f), pt(7, 14), pt(3, 15)});
        path({pt(10.5f, 4.5f), pt(13.5f, 7.5f)});
        if (*action == EditorAction::Highlighter) path({pt(3, 16), pt(16, 16)});
        break;
    case EditorAction::Text:
        path({pt(3, 5), pt(3, 3), pt(15, 3), pt(15, 5)});
        path({pt(9, 3), pt(9, 15)});
        path({pt(6, 15), pt(12, 15)});
        break;
    case EditorAction::Number:
        circle(9, 9, 7, 7);
        path({pt(7, 7), pt(9, 5.5f), pt(9, 12.5f)});
        path({pt(7, 12.5f), pt(11, 12.5f)});
        break;
    case EditorAction::Mosaic:
        rect(2, 2, 14, 14);
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 3; ++x) {
                if ((x + y) % 2 == 0) rect(3.f + 4.f * x, 3.f + 4.f * y, 4, 4, true);
            }
        }
        break;
    case EditorAction::Undo:
    case EditorAction::Redo: {
        const auto p = [&](float x, float y) { return pt(*action == EditorAction::Undo ? x : 18 - x, y); };
        path({p(6, 3), p(2, 7), p(6, 11)});
        path({p(2, 7), p(11, 7), p(14, 8), p(16, 10.5f), p(15.5f, 13), p(13, 15), p(8, 15)});
        break;
    }
    case EditorAction::Copy:
        rect(3, 6, 9, 10);
        path({pt(6, 3), pt(15, 3), pt(15, 13)});
        break;
    case EditorAction::Save:
    case EditorAction::QuickSave:
        path({pt(9, 2), pt(9, 11)});
        path({pt(5, 7), pt(9, 11), pt(13, 7)});
        path({pt(2.5f, 11), pt(2.5f, 15), pt(15.5f, 15), pt(15.5f, 11)});
        break;
    case EditorAction::Pin:
        path({pt(9, 2), pt(16, 9), pt(13, 9), pt(10, 12), pt(9, 14), pt(4, 9), pt(6, 8), pt(9, 5), pt(9, 2)});
        path({pt(6.5f, 11.5f), pt(2, 16)});
        break;
    case EditorAction::Recognize:
        path({pt(6, 2), pt(2, 2), pt(2, 6)});
        path({pt(12, 2), pt(16, 2), pt(16, 6)});
        path({pt(2, 12), pt(2, 16), pt(6, 16)});
        path({pt(16, 12), pt(16, 16), pt(12, 16)});
        path({pt(5, 6), pt(13, 6)});
        path({pt(5, 9), pt(13, 9)});
        path({pt(5, 12), pt(10, 12)});
        break;
    case EditorAction::Reselect:
        path({pt(15, 7), pt(13, 4), pt(9, 3), pt(5, 4), pt(3, 7), pt(3, 12), pt(6, 15), pt(10, 15), pt(14, 12)});
        path({pt(15, 3), pt(15, 7), pt(11, 7)});
        break;
    case EditorAction::Close:
        path({pt(4, 4), pt(14, 14)});
        path({pt(14, 4), pt(4, 14)});
        break;
    default:
        break;
    }
}

}
