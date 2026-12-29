#include "wm/niri/niri.hpp"

#include <source_location>
#include <stdexcept>

namespace {

using enum WorkspaceOccupancy;

void check(bool condition, std::source_location source = std::source_location::current())
{
    if (!condition) {
        throw std::runtime_error("unexpected Niri state at line " + std::to_string(source.line()));
    }
}

constexpr auto subscribed = R"({"Ok":"Handled"})";
constexpr auto workspaces = R"({"WorkspacesChanged":{"workspaces":[
    {"id":7,"is_focused":true,"active_window_id":null},
    {"id":9,"is_focused":false,"active_window_id":null}]}})";
constexpr auto empty = R"({"WindowsChanged":{"windows":[]}})";
constexpr auto no_focus = R"({"WindowFocusChanged":{"id":null}})";

void snapshots()
{
    NiriEventStream stream;
    check(!stream.apply(subscribed));
    check(stream.apply(empty)->workspace == Unknown);
    check(stream.apply(workspaces)->workspace == Empty);
    check(stream.apply(R"({"WorkspacesChanged":{"workspaces":[]}})")->workspace == Unknown);
    check(stream.apply(R"({"WorkspacesChanged":{"workspaces":[
        {"id":7,"is_focused":false,"is_active":true,"active_window_id":null}]}})")->workspace == Unknown);
    check(stream.apply(workspaces)->workspace == Empty);
    check(stream.apply(R"({"WindowsChanged":{"windows":null}})")->workspace == Unknown);
    check(stream.apply(no_focus)->workspace == Unknown);
    check(stream.apply(empty)->workspace == Empty);
    check(!stream.apply("not JSON"));
    check(!stream.apply(R"({"KeyboardLayoutSwitched":{"idx":0}})"));
    check(stream.apply(R"({"WorkspacesChanged":{"workspaces":[
        {"id":7,"is_focused":true,"active_window_id":null},
        {"id":9,"is_focused":true,"active_window_id":null}]}})")->workspace == Unknown);
}

void focus()
{
    NiriEventStream stream;
    stream.apply(subscribed);
    check(stream.apply(workspaces)->workspace == Unknown);
    const auto first = stream.apply(R"({"WindowsChanged":{"windows":[
        {"id":18446744073709551615,"is_focused":true,"workspace_id":7,"app_id":"edit","pid":55,"title":"x"},
        {"id":0,"is_focused":false,"workspace_id":7,"app_id":null,"pid":null,"title":null}]}})");
    check(first && first->wm == WMKind::niri && first->workspace == Occupied);
    check(first->window_id == "18446744073709551615" && first->app == "edit"
        && first->pid == 55 && first->title == "x");
    check(!stream.apply(R"({"WindowFocusTimestampChanged":{"id":0,"focus_timestamp":null}})"));
    check(!stream.apply(R"({"WindowFocusChanged":{"id":-1}})"));
    const auto selected = stream.apply(R"({"WorkspaceActiveWindowChanged":{"workspace_id":7,"active_window_id":0}})");
    check(selected->window_id == first->window_id);
    const auto other = stream.apply(R"({"WindowFocusChanged":{"id":0}})");
    check(other->window_id == "0" && !other->pid && !other->app && !other->title);
    const auto lost = stream.apply(no_focus);
    check(!lost->window_id && lost->workspace == Occupied);
    check(stream.apply(R"({"WindowClosed":{"id":0}})")->workspace == Occupied);
    check(stream.apply(R"({"WindowClosed":{"id":18446744073709551615}})")->workspace == Empty);
}

void moves_and_overview()
{
    NiriEventStream stream;
    stream.apply(subscribed);
    stream.apply(workspaces);
    stream.apply(empty);
    // Selection may arrive before the corresponding window. Never infer focus from it.
    check(stream.apply(R"({"WorkspaceActiveWindowChanged":{"workspace_id":7,"active_window_id":5}})")->workspace == Unknown);
    check(stream.apply(R"({"WindowOpenedOrChanged":{"window":{"id":5,"workspace_id":7,"is_focused":false}}})")->workspace == Occupied);
    check(stream.apply(R"({"WorkspaceActiveWindowChanged":{"workspace_id":7,"active_window_id":null}})")->workspace == Occupied);
    check(stream.apply(R"({"WorkspaceActivated":{"id":9,"focused":false}})")->workspace == Occupied);
    check(stream.apply(R"({"WorkspaceActivated":{"id":9,"focused":true}})")->workspace == Empty);
    // A replacement may remove the old workspace before announcing the move.
    check(stream.apply(R"({"WorkspacesChanged":{"workspaces":[
        {"id":9,"is_focused":true,"active_window_id":null}]}})")->workspace == Unknown);
    check(stream.apply(R"({"WindowOpenedOrChanged":{"window":{"id":5,"workspace_id":null,"is_focused":false}}})")->workspace == Unknown);
    check(stream.apply(R"({"WindowOpenedOrChanged":{"window":{"id":5,"workspace_id":9,"is_focused":true}}})")->window_id == "5");
    check(!stream.apply(R"({"OverviewOpenedOrClosed":{"is_open":true}})")->window_id);
    check(stream.apply(empty)->workspace == Unknown);
    check(stream.apply(R"({"OverviewOpenedOrClosed":{"is_open":false}})")->workspace == Empty);
    check(stream.apply(R"({"WindowFocusChanged":{"id":123}})")->workspace == Unknown);
    check(stream.apply(no_focus)->workspace == Empty);
    check(stream.apply(R"({"WorkspaceActivated":{"id":77,"focused":true}})")->workspace == Unknown);
}

}

int main()
{
    snapshots();
    focus();
    moves_and_overview();
}
