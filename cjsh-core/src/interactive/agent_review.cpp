/*
  agent_review.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2026 Caden Finley

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#include "agent_review.h"

#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "agent_json.h"
#include "isocline.h"
#include "prompt.h"

namespace agent_session {
namespace {
using agent_json::quote;
using agent_json::Value;

Review question(const Value& params) {
    Review review;
    review.cancel = R"({"answers":{}})";
    const auto& questions = params["questions"].items;
    if (questions.size() != 1) {
        return review;
    }
    const auto& q = questions.front();
    if (q["id"].text.empty() || q["isSecret"].raw == "true" || q["question"].text.empty() ||
        q["options"].items.size() > 32) {
        return review;
    }
    review.summary = "Question " + q["question"].text;
    for (const auto& option : q["options"].items) {
        const auto& label = option["label"].text;
        if (!label.empty()) {
            review.choices.push_back({prompt::caret_notation(label, false),
                                      "{\"answers\":{" + quote(q["id"].text) + ":{\"answers\":[" +
                                          quote(label) + "]}}}"});
        }
    }
    if (!review.choices.empty()) {
        review.choices.push_back({"Skip question", review.cancel});
    }
    return review;
}

bool known_permissions(const Value& permissions) {
    if (permissions.fields.empty()) {
        return false;
    }
    for (const auto& [name, profile] : permissions.fields) {
        if ((name != "fileSystem" && name != "network") ||
            (!profile.is('{') && profile.raw != "null")) {
            return false;
        }
        for (const auto& field : profile.fields) {
            const auto& key = field.first;
            if (name == "network" ? key != "enabled"
                                  : key != "entries" && key != "globScanMaxDepth" &&
                                        key != "read" && key != "write") {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

Review acp_review(const Value& params, const std::string& directory) {
    Review review;
    review.cancel = R"({"outcome":{"outcome":"cancelled"}})";
    const auto& call = params["toolCall"];
    if (call["title"].text.empty()) {
        return review;
    }
    review.summary = "Tool in " + quote(directory) + " " + quote(call["title"].text);
    if (!call["rawInput"].raw.empty()) {
        review.summary += " " + std::string(call["rawInput"].raw);
    }
    std::string allow;
    std::string deny = review.cancel;
    std::set<std::string> ids;
    for (const auto& option : params["options"].items) {
        const auto& id = option["optionId"].text;
        if (id.empty() || !ids.insert(id).second) {
            return review;
        }
        const auto result =
            "{\"outcome\":{\"outcome\":\"selected\",\"optionId\":" + quote(id) + "}}";
        const auto& kind = option["kind"].text;
        if (kind == "allow_once") {
            allow = result;
        } else if (kind == "reject_once") {
            deny = result;
        }
    }
    review.choices.push_back({"Deny", deny});
    if (!allow.empty()) {
        review.choices.push_back({"Allow once", allow, true});
    }
    return review;
}

Review codex_review(const std::string& method, const Value& params, const std::string& directory,
                    const std::string& changes) {
    Review review;
    if (method == "item/tool/requestUserInput") {
        return question(params);
    }
    const auto& cwd = params["cwd"].text.empty() ? directory : params["cwd"].text;
    if (method == "mcpServer/elicitation/request") {
        review.cancel = R"({"action":"decline"})";
    } else if (method == "execCommandApproval" || method == "applyPatchApproval") {
        review.cancel = R"({"decision":"abort"})";
    } else if (method == "item/tool/call") {
        review.cancel = R"({"success":false,"errorMessage":"cjsh cannot run this client tool."})";
    } else if (method == "item/permissions/requestApproval") {
        const auto& permissions = params["permissions"];
        review.cancel = R"({"permissions":{},"scope":"turn"})";
        if (!known_permissions(permissions)) {
            return review;
        }
        review.summary =
            "Permissions for this turn in " + quote(cwd) + " " + std::string(permissions.raw);
        review.choices = {
            {"Deny", review.cancel},
            {"Allow for this turn",
             "{\"permissions\":" + std::string(permissions.raw) + ",\"scope\":\"turn\"}", true}};
    } else if (method == "item/commandExecution/requestApproval" ||
               method == "item/fileChange/requestApproval") {
        review.cancel = R"({"decision":"cancel"})";
        if (method == "item/commandExecution/requestApproval") {
            const auto& command = params["command"].text;
            const auto& kind = params["kind"].text;
            if (command.empty() || (!kind.empty() && kind != "command" && kind != "humanCommand")) {
                return review;
            }
            review.summary = "Command in " + quote(cwd) + " " + quote(command);
            if (params["networkApprovalContext"].is('{')) {
                review.summary += " Network " + std::string(params["networkApprovalContext"].raw);
            }
        } else {
            if (changes.empty() || !params["grantRoot"].text.empty()) {
                return review;
            }
            review.patch_id = params["itemId"].text;
            review.summary = "File changes in " + quote(cwd) + " " + changes;
        }
        review.choices = {{"Deny", R"({"decision":"decline"})"},
                          {"Allow once", R"({"decision":"accept"})", true}};
    }
    if (!params["environmentId"].text.empty()) {
        review.summary += " Environment " + quote(params["environmentId"].text);
    }
    if (!params["reason"].text.empty()) {
        review.summary += " Reason " + quote(params["reason"].text);
    }
    return review;
}

size_t Review::select() const {
    std::vector<ic_menu_item_t> items{{"Keep pending", summary.c_str(), nullptr}};
    for (const auto& choice : choices) {
        items.push_back({choice.label.c_str(), summary.c_str(), nullptr});
    }
    size_t selected = 0;
    return ic_show_menu("agent review: ", items.data(), items.size(), &selected) ? selected : 0;
}

}  // namespace agent_session
