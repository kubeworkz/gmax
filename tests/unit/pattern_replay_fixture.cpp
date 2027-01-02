// Reads a patterns.json a masked run wrote, replays every pattern against the
// design it was computed for, and exits non-zero when a pattern needs a state
// seed or fails to reproduce its fault. The replay seeds the PPI values the
// record carries; a detection that reads state the record cannot seed must still
// fail here loudly instead of passing as a replayable vector.
//
// usage: pattern_replay_fixture <design.dfdb> <patterns.json>

#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/db.h"
#include "core/frontend/json.h"
#include "core/pattern/pattern.h"
#include "core/pattern/replay.h"
#include "core/sim/logic.h"

namespace db = gmax::db;
namespace frontend = gmax::frontend;
namespace pattern = gmax::pattern;
namespace sim = gmax::sim;

namespace {

bool string_field(const frontend::JsonValue& object, const std::string_view key, std::string& out) {
    const frontend::JsonValue* value = object.find(key);
    if (value == nullptr || !value->is_string()) {
        return false;
    }
    out = value->text;
    return true;
}

bool number_field(const frontend::JsonValue& object, const std::string_view key, double& out) {
    const frontend::JsonValue* value = object.find(key);
    if (value == nullptr || !value->is_number()) {
        return false;
    }
    out = value->number;
    return true;
}

bool logic4_of(const std::string& token, sim::Logic4& out) {
    if (token == "0") {
        out = sim::Logic4::Zero;
    } else if (token == "1") {
        out = sim::Logic4::One;
    } else if (token == "x") {
        out = sim::Logic4::X;
    } else if (token == "z") {
        out = sim::Logic4::Z;
    } else {
        return false;
    }
    return true;
}

db::NetId net_named(const db::DesignDb& database, const std::string& name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (database.strings().at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

bool read_pattern(const db::DesignDb& database, const frontend::JsonValue& node,
                  pattern::Pattern& out, std::string& error) {
    double number = 0.0;
    const frontend::JsonValue* fault = node.find("fault");
    if (fault == nullptr || !fault->is_object()) {
        error = "a pattern has no fault object";
        return false;
    }
    if (!number_field(node, "id", number)) {
        error = "a pattern has no id";
        return false;
    }
    out.id = static_cast<std::uint32_t>(number);
    if (!string_field(*fault, "name", out.fault_name)) {
        error = "a pattern's fault has no name";
        return false;
    }
    if (number_field(*fault, "net", number)) {
        out.fault.net = static_cast<db::NetId>(number);
    } else {
        // A hand-written pattern may name the fault instead of pinning a database
        // id; the record a run writes always carries both.
        out.fault.net = net_named(database, out.fault_name);
        if (out.fault.net == db::kInvalidId) {
            error = "a pattern names the fault '" + out.fault_name + "', which the design lacks";
            return false;
        }
    }
    if (!number_field(*fault, "stuck", number) || (number != 0.0 && number != 1.0)) {
        error = "a pattern's fault has no stuck value";
        return false;
    }
    out.fault.stuck = number == 1.0 ? sim::StuckValue::One : sim::StuckValue::Zero;
    if (!number_field(node, "cycle", number)) {
        error = "a pattern has no cycle";
        return false;
    }
    out.cycle = static_cast<std::uint32_t>(number);
    if (!number_field(node, "group", number)) {
        error = "a pattern has no group";
        return false;
    }
    out.group = static_cast<std::uint32_t>(number);

    const frontend::JsonValue* drive = node.find("drive");
    if (drive == nullptr || !drive->is_array()) {
        error = "a pattern has no drive array";
        return false;
    }
    for (const std::shared_ptr<frontend::JsonValue>& entry : drive->array) {
        std::string name;
        std::string token;
        if (!string_field(*entry, "name", name) || !string_field(*entry, "value", token)) {
            error = "a drive entry is not a name/value pair";
            return false;
        }
        pattern::PatternDrive item;
        item.name = std::move(name);
        if (!logic4_of(token, item.value)) {
            error = "a drive entry has the unknown value '" + token + "'";
            return false;
        }
        out.drive.push_back(std::move(item));
    }

    const frontend::JsonValue* ppi = node.find("ppi");
    if (ppi != nullptr) {
        if (!ppi->is_array()) {
            error = "a pattern's ppi field is not an array";
            return false;
        }
        for (const std::shared_ptr<frontend::JsonValue>& entry : ppi->array) {
            std::string name;
            std::string token;
            if (!string_field(*entry, "name", name) || !string_field(*entry, "value", token)) {
                error = "a ppi entry is not a name/value pair";
                return false;
            }
            pattern::PatternPpi item;
            item.name = std::move(name);
            if (!logic4_of(token, item.value)) {
                error = "a ppi entry has the unknown value '" + token + "'";
                return false;
            }
            out.ppi.push_back(std::move(item));
        }
    }

    const frontend::JsonValue* observations = node.find("observations");
    if (observations == nullptr || !observations->is_array()) {
        error = "a pattern has no observations array";
        return false;
    }
    for (const std::shared_ptr<frontend::JsonValue>& entry : observations->array) {
        std::string name;
        std::string token;
        if (!string_field(*entry, "name", name) || !string_field(*entry, "expected", token)) {
            error = "an observation is not a name/expected pair";
            return false;
        }
        pattern::PatternObservation item;
        item.name = std::move(name);
        if (!logic4_of(token, item.expected)) {
            error = "an observation has the unknown expected value '" + token + "'";
            return false;
        }
        const frontend::JsonValue* masked = entry->find("masked");
        if (masked == nullptr) {
            error = "an observation has no masked field";
            return false;
        }
        if (masked->kind == frontend::JsonValue::Kind::Object) {
            if (!number_field(*masked, "cycle", number)) {
                error = "a masked observation has no cycle";
                return false;
            }
            item.masked_cycle = static_cast<std::uint32_t>(number);
        } else if (masked->kind != frontend::JsonValue::Kind::Null) {
            error = "an observation's masked field is neither null nor a cycle";
            return false;
        }
        out.observations.push_back(std::move(item));
    }
    return true;
}

std::string_view status_name(const pattern::ReplayStatus status) {
    switch (status) {
    case pattern::ReplayStatus::Detected:
        return "detected";
    case pattern::ReplayStatus::NeedsStateSeeding:
        return "needs state seeding";
    case pattern::ReplayStatus::Undetected:
        return "undetected";
    case pattern::ReplayStatus::Invalid:
        return "invalid";
    }
    return "invalid";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: pattern_replay_fixture <design.dfdb> <patterns.json>" << std::endl;
        return 1;
    }

    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(argv[1], database);
    if (!loaded.ok()) {
        std::cerr << "gmax: cannot load design '" << argv[1] << "': " << loaded.message()
                  << std::endl;
        return 1;
    }

    std::ifstream input(argv[2], std::ios::binary);
    if (!input) {
        std::cerr << "gmax: cannot read pattern report '" << argv[2] << "'" << std::endl;
        return 1;
    }
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());

    frontend::JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        std::cerr << "gmax: cannot parse pattern report: " << parse_error << std::endl;
        return 1;
    }
    std::string schema;
    if (!string_field(root, "schema", schema) || schema != "gmax-patterns-2") {
        std::cerr << "gmax: the pattern report is not gmax-patterns-2" << std::endl;
        return 1;
    }
    const frontend::JsonValue* patterns = root.find("patterns");
    if (patterns == nullptr || !patterns->is_array()) {
        std::cerr << "gmax: the pattern report has no patterns array" << std::endl;
        return 1;
    }

    std::size_t detected = 0;
    std::size_t needs_state = 0;
    std::size_t failed = 0;
    for (const std::shared_ptr<frontend::JsonValue>& node : patterns->array) {
        pattern::Pattern item;
        std::string read_error;
        if (!read_pattern(database, *node, item, read_error)) {
            std::cerr << "gmax: " << read_error << std::endl;
            ++failed;
            continue;
        }
        const pattern::ReplayResult result =
            pattern::replay_pattern(database.flat(), database.strings(), item);
        std::cerr << "pattern " << item.id << " fault " << item.fault_name << ": "
                  << status_name(result.status);
        if (!result.detail.empty()) {
            std::cerr << ": " << result.detail;
        }
        std::cerr << std::endl;
        switch (result.status) {
        case pattern::ReplayStatus::Detected:
            ++detected;
            break;
        case pattern::ReplayStatus::NeedsStateSeeding:
            ++needs_state;
            break;
        case pattern::ReplayStatus::Undetected:
        case pattern::ReplayStatus::Invalid:
            ++failed;
            break;
        }
    }

    std::cerr << "replayed: " << patterns->array.size() << " detected: " << detected
              << " needs_state: " << needs_state << " failed: " << failed << std::endl;
    if (needs_state != 0) {
        std::cerr << "gmax: " << needs_state
                  << " pattern(s) need state seeding; this pattern IR slice records none"
                  << std::endl;
        return 2;
    }
    return failed == 0 ? 0 : 3;
}
