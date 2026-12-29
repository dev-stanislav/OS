#include <minikit/minikit.h>

#include <cerrno>
#include <cmath>
#include <cstdlib>

namespace {

void openCalculator()
{
    auto* window = mk::Window::create({.title = tr("Calculator"), .size = {360, 220}});
    auto* column = window->setContent<mk::VStack>(10, mk::Insets(20));
    auto* first = column->add<mk::TextField>("", tr("First number"));
    auto* second = column->add<mk::TextField>("", tr("Second number"));
    auto* result = column->add<mk::Label>("");
    auto* row = column->add<mk::HStack>(8);

    auto calculate = [first, second, result](char operation) {
        const std::string a = first->text(), b = second->text();
        char *endA = nullptr, *endB = nullptr;
        errno = 0;
        double x = std::strtod(a.c_str(), &endA);
        bool invalidA = errno == ERANGE || endA == a.c_str() || *endA != '\0' || !std::isfinite(x);
        errno = 0;
        double y = std::strtod(b.c_str(), &endB);
        if (invalidA || errno == ERANGE || endB == b.c_str() || *endB != '\0' || !std::isfinite(y)) {
            result->setText(tr("Enter two valid numbers."));
            return;
        }
        if (operation == '/' && y == 0) {
            result->setText(tr("Cannot divide by zero."));
            return;
        }
        double value = operation == '+' ? x + y : operation == '-' ? x - y :
                       operation == '*' ? x * y : x / y;
        result->setText(std::isfinite(value) ? base::format("%.10g", value) : tr("Result is out of range."));
    };
    row->add<mk::Button>("+", [calculate] { calculate('+'); });
    row->add<mk::Button>("-", [calculate] { calculate('-'); });
    row->add<mk::Button>("×", [calculate] { calculate('*'); });
    row->add<mk::Button>("÷", [calculate] { calculate('/'); });
    window->show();
    first->focus();
}

}  // namespace

int main(int argc, char** argv)
{
    mk::Application app("calculator", argc, argv);
    base::loadTranslations(app.resource("uk.lang"));
    app.onLaunch = openCalculator;
    return app.run();
}
