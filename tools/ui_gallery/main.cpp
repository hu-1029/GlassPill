#include <gp/ui/framework/app_window.h>

#include <memory>

namespace
{
using namespace gp::ui::framework;

class Greeting final : public Element
{
    void OnRender(Canvas& canvas, const Theme& theme) override
    {
        canvas.Text(L"你好，GlassPill", {32, Bounds().y + 20, Bounds().width, 40}, 28, theme.text);
    }
};
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int command)
try
{
    gp::ui::framework::AppWindow window;
    if (FAILED(window.Create(L"GlassPill · UI Gallery", {800, 560})) ||
        FAILED(window.SetContent(std::make_unique<Greeting>())) || FAILED(window.Show(command)))
        return 1;
    return window.RunMessageLoop().ValueOr(1);
}
catch (...)
{
    return 1;
}
