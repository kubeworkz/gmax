#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/dft/drc.h"
#include "core/frontend/json.h"

namespace gmax::drc {
namespace {

using frontend::JsonValue;

bool digits(const std::string_view text, const std::size_t begin, const std::size_t length,
            int& value) {
    if (begin + length > text.size()) {
        return false;
    }
    value = 0;
    for (std::size_t i = begin; i < begin + length; ++i) {
        const char character = text[i];
        if (character < '0' || character > '9') {
            return false;
        }
        value = value * 10 + (character - '0');
    }
    return true;
}

int days_in_month(const int year, const int month) {
    switch (month) {
    case 1:
    case 3:
    case 5:
    case 7:
    case 8:
    case 10:
    case 12:
        return 31;
    case 4:
    case 6:
    case 9:
    case 11:
        return 30;
    case 2: {
        const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        return leap ? 29 : 28;
    }
    default:
        return 0;
    }
}

// YYYY-MM-DD with a calendar check, so "2027-02-30" cannot pass as a date and
// the string comparison against `today` is then also a date comparison.
bool valid_date(const std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    int year = 0;
    int month = 0;
    int day = 0;
    if (!digits(text, 0, 4, year) || !digits(text, 5, 2, month) || !digits(text, 8, 2, day)) {
        return false;
    }
    if (year < 1 || month < 1 || month > 12 || day < 1 || day > days_in_month(year, month)) {
        return false;
    }
    return true;
}

struct Field {
    const char* name;
    std::string Waiver::*member;
    bool required;
};

std::string waiver_label(const std::size_t index) { return "waiver " + std::to_string(index + 1); }

}  // namespace

std::string utc_today() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    (void)gmtime_s(&tm, &now);
#else
    (void)gmtime_r(&now, &tm);
#endif
    char text[11] = {};
    const int written = std::snprintf(text, sizeof(text), "%04d-%02d-%02d", tm.tm_year + 1900,
                                      tm.tm_mon + 1, tm.tm_mday);
    if (written != 10) {
        return std::string();
    }
    return std::string(text);
}

WaiverLoadResult load_waivers_file(const std::string& path, const std::string_view today) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        WaiverLoadResult result;
        result.errors.push_back("cannot open waiver file '" + path + "'");
        return result;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return load_waivers(buffer.str(), today);
}

WaiverLoadResult load_waivers(const std::string_view text, const std::string_view today) {
    WaiverLoadResult result;

    JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("waiver file is not valid JSON: " + parse_error);
        return result;
    }
    if (!root.is_object()) {
        result.errors.push_back("waiver file must be a JSON object");
        return result;
    }
    const JsonValue* list = root.find("waivers");
    if (list == nullptr || !list->is_array()) {
        result.errors.push_back("waiver file needs a 'waivers' array");
        return result;
    }

    const Field fields[] = {
        {"rule", &Waiver::rule, true},     {"subject", &Waiver::subject, false},
        {"owner", &Waiver::owner, true},   {"reason", &Waiver::reason, true},
        {"expiry", &Waiver::expiry, true},
    };

    for (std::size_t index = 0; index < list->array.size(); ++index) {
        const JsonValue& entry = *list->array[index];
        const std::string label = waiver_label(index);
        if (!entry.is_object()) {
            result.errors.push_back(label + ": entry must be a JSON object");
            continue;
        }
        Waiver waiver;
        bool entry_ok = true;
        for (const Field& field : fields) {
            const JsonValue* value = entry.find(field.name);
            if (value == nullptr) {
                if (field.required) {
                    result.errors.push_back(label + ": '" + field.name + "' is missing");
                    entry_ok = false;
                }
                continue;
            }
            if (!value->is_string()) {
                result.errors.push_back(label + ": '" + field.name + "' must be a string");
                entry_ok = false;
                continue;
            }
            waiver.*(field.member) = value->text;
        }
        if (!entry_ok) {
            continue;
        }
        if (find_rule(waiver.rule) == nullptr) {
            result.errors.push_back(label + ": '" + waiver.rule + "' is not a DRC rule id");
            entry_ok = false;
        }
        if (waiver.owner.empty()) {
            result.errors.push_back(label + ": owner is empty");
            entry_ok = false;
        }
        if (waiver.reason.empty()) {
            result.errors.push_back(label + ": reason is empty");
            entry_ok = false;
        }
        if (!valid_date(waiver.expiry)) {
            result.errors.push_back(label + ": expiry '" + waiver.expiry +
                                    "' is not a valid YYYY-MM-DD date");
            entry_ok = false;
        } else if (waiver.expiry < today) {
            result.errors.push_back(label + ": expiry " + waiver.expiry + " is before " +
                                    std::string(today) + ", so the waiver is expired");
            entry_ok = false;
        }
        if (entry_ok) {
            result.waivers.push_back(std::move(waiver));
        }
    }

    result.ok = result.errors.empty();
    if (!result.ok) {
        result.waivers.clear();
    }
    return result;
}

}  // namespace gmax::drc
