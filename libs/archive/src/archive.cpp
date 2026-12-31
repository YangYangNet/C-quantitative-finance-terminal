#include "qft/archive/archive.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>
#include <utility>

#include "qft/core/sha256.hpp"

namespace qft::archive {

namespace fs = std::filesystem;

namespace {

core::Error io_error(const std::string& message) {
  return core::make_error(core::Status::io_error, message, __FILE__, __LINE__);
}

void append_json_string(std::string& out, std::string_view text) {
  out.push_back('"');
  for (const unsigned char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          static constexpr char kHex[] = "0123456789abcdef";
          out += "\\u00";
          out.push_back(kHex[(c >> 4) & 0x0f]);
          out.push_back(kHex[c & 0x0f]);
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
}

void append_assumptions(std::string& out, const engine::FillAssumptions& a) {
  out += "{\"slippage_bps\":";
  out += std::to_string(a.slippage_bps);
  out += ",\"fee_bps\":";
  out += std::to_string(a.fee_bps);
  out += ",\"min_fee\":";
  append_json_string(out, decimal8(a.min_fee.v));
  out += ",\"max_volume_ratio_bps\":";
  out += std::to_string(a.max_volume_ratio_bps);
  out += ",\"pricing\":";
  append_json_string(out, engine::to_string(a.pricing));
  out += ",\"rules\":{\"enforce_lot_size\":";
  out += a.rules.enforce_lot_size ? "true" : "false";
  out += ",\"lot_size\":";
  out += std::to_string(a.rules.lot_size);
  out += ",\"t_plus_one\":";
  out += a.rules.t_plus_one ? "true" : "false";
  out += ",\"price_limit\":";
  out += a.rules.price_limit ? "true" : "false";
  out += "}";
  out.push_back('}');
}

// 交易约束文本：全部关闭时返回空串，保证历史档案的可比键不被追溯改变。
std::string rules_text(const engine::TradingRules& r) {
  if (!r.enforce_lot_size && !r.t_plus_one && !r.price_limit) return {};
  return "rules=lot:" + std::to_string(r.enforce_lot_size ? 1 : 0) + ":" +
         std::to_string(r.lot_size) + ",t1:" + std::to_string(r.t_plus_one ? 1 : 0) +
         ",limit:" + std::to_string(r.price_limit ? 1 : 0) + "\n";
}

void append_params(std::string& out, const std::map<std::string, std::string>& params) {
  out.push_back('{');
  bool first = true;
  for (const auto& [key, value] : params) {
    if (!first) out.push_back(',');
    first = false;
    append_json_string(out, key);
    out.push_back(':');
    append_json_string(out, value);
  }
  out.push_back('}');
}

void append_symbols(std::string& out, const std::vector<std::string>& symbols) {
  out.push_back('[');
  for (std::size_t i = 0; i < symbols.size(); ++i) {
    if (i != 0) out.push_back(',');
    append_json_string(out, symbols[i]);
  }
  out.push_back(']');
}

void append_quote(std::string& out, const market::Quote& q) {
  out += "{\"ts\":";
  append_json_string(out, std::to_string(q.ts));
  out += ",\"symbol\":";
  append_json_string(out, q.symbol);
  out += ",\"last\":";
  append_json_string(out, decimal8(q.last.v));
  out += ",\"prev_close\":";
  append_json_string(out, decimal8(q.prev_close.v));
  out += ",\"open\":";
  append_json_string(out, decimal8(q.open.v));
  out += ",\"high\":";
  append_json_string(out, decimal8(q.high.v));
  out += ",\"low\":";
  append_json_string(out, decimal8(q.low.v));
  out += ",\"volume_lots\":";
  out += std::to_string(q.volume_lots);
  out += ",\"turnover\":";
  append_json_string(out, decimal8(q.turnover.v));
  out += ",\"quality\":";
  out += std::to_string(q.quality);
  out.push_back('}');
}

void append_bar(std::string& out, const market::Bar& b) {
  out += "{\"ts\":";
  append_json_string(out, std::to_string(b.ts));
  out += ",\"symbol\":";
  append_json_string(out, b.symbol);
  out += ",\"open\":";
  append_json_string(out, decimal8(b.open.v));
  out += ",\"high\":";
  append_json_string(out, decimal8(b.high.v));
  out += ",\"low\":";
  append_json_string(out, decimal8(b.low.v));
  out += ",\"close\":";
  append_json_string(out, decimal8(b.close.v));
  out += ",\"volume_lots\":";
  out += std::to_string(b.volume_lots);
  out += ",\"quality\":";
  out += std::to_string(b.quality);
  out.push_back('}');
}

void append_fill_fields(std::string& out, const engine::VirtualFill& f) {
  out += "{\"ts\":";
  append_json_string(out, std::to_string(f.ts));
  out += ",\"qty\":";
  out += std::to_string(f.qty);
  out += ",\"price\":";
  append_json_string(out, decimal8(f.price.v));
  out += ",\"fee\":";
  append_json_string(out, decimal8(f.fee.v));
  out += ",\"realized_pnl\":";
  append_json_string(out, decimal8(f.realized_pnl.v));
  out.push_back('}');
}

std::string fill_record(const engine::VirtualFill& f) {
  std::string out;
  out += "{\"decision_id\":";
  append_json_string(out, f.decision_id);
  out += ",\"decision_ts\":";
  append_json_string(out, std::to_string(f.decision_ts));
  out += ",\"ts\":";
  append_json_string(out, std::to_string(f.ts));
  out += ",\"symbol\":";
  append_json_string(out, f.symbol);
  out += ",\"action\":";
  append_json_string(out, engine::to_string(f.action));
  out += ",\"qty\":";
  out += std::to_string(f.qty);
  out += ",\"price\":";
  append_json_string(out, decimal8(f.price.v));
  out += ",\"fee\":";
  append_json_string(out, decimal8(f.fee.v));
  out += ",\"realized_pnl\":";
  append_json_string(out, decimal8(f.realized_pnl.v));
  out.push_back('}');
  return out;
}

std::string sample_record(const engine::TrainingSample& s) {
  std::string out;
  out += "{\"sample_id\":";
  append_json_string(out, s.sample_id);
  out += ",\"decision_id\":";
  append_json_string(out, s.decision_id);
  out += ",\"ts\":";
  append_json_string(out, std::to_string(s.ts));
  out += ",\"symbol\":";
  append_json_string(out, s.symbol);
  out += ",\"fill_price\":";
  append_json_string(out, decimal8(s.fill_price.v));
  out += ",\"qty\":";
  out += std::to_string(s.qty);
  out += ",\"reason\":";
  append_json_string(out, s.reason);
  out += ",\"assumptions\":";
  append_assumptions(out, s.assumptions);
  out += ",\"realized_pnl\":";
  append_json_string(out, decimal8(s.realized_pnl.v));
  out.push_back('}');
  return out;
}

std::string rejection_record(const engine::Rejection& r) {
  std::string out;
  out += "{\"decision_id\":";
  append_json_string(out, r.decision_id);
  out += ",\"reason\":";
  append_json_string(out, r.reason);
  out.push_back('}');
  return out;
}

std::string decision_record(const ExperimentMeta& meta, const std::string& experiment_id,
                            const engine::Decision& d,
                            const strategy::DecisionInputSnapshot* snapshot,
                            const engine::VirtualFill* fill, const std::string* rejection,
                            const std::string* sample_id) {
  std::string out;
  out += "{\"schema_version\":1,\"experiment_id\":";
  append_json_string(out, experiment_id);
  out += ",\"decision_id\":";
  append_json_string(out, d.decision_id);
  out += ",\"ts\":";
  append_json_string(out, std::to_string(d.ts));
  out += ",\"symbol\":";
  append_json_string(out, d.symbol);
  out += ",\"action\":";
  append_json_string(out, engine::to_string(d.action));
  out += ",\"qty\":";
  out += std::to_string(d.qty);
  out += ",\"reason\":";
  append_json_string(out, d.reason);
  out += ",\"model\":";
  append_json_string(out, meta.model);
  out += ",\"model_version\":";
  append_json_string(out, d.model_version);
  out += ",\"params\":";
  append_params(out, meta.params);
  out += ",\"assumptions\":";
  append_assumptions(out, meta.assumptions);

  market::Quote q{};
  const std::vector<market::Bar>* bars = nullptr;
  if (snapshot != nullptr) {
    q = snapshot->quote;
    bars = &snapshot->bars;
  }
  out += ",\"price_evidence\":";
  append_quote(out, q);
  out += ",\"input_bars\":[";
  if (bars != nullptr) {
    for (std::size_t i = 0; i < bars->size(); ++i) {
      if (i != 0) out.push_back(',');
      append_bar(out, (*bars)[i]);
    }
  }
  out.push_back(']');

  const char* status = fill != nullptr ? "filled" : (rejection != nullptr ? "rejected" : "discarded");
  out += ",\"status\":";
  append_json_string(out, status);
  if (rejection != nullptr) {
    out += ",\"rejection_reason\":";
    append_json_string(out, *rejection);
  }
  out += ",\"fill\":";
  if (fill != nullptr) {
    append_fill_fields(out, *fill);
  } else {
    out += "null";
  }
  out += ",\"sample_id\":";
  if (sample_id != nullptr) {
    append_json_string(out, *sample_id);
  } else {
    out += "null";
  }
  out.push_back('}');
  return out;
}

core::Result<std::string> read_text(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return core::Result<std::string>::fail(io_error("无法读取文件: " + path.string()));
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return core::Result<std::string>::ok(std::move(content));
}

core::VoidResult write_atomic(const fs::path& path, const std::string& content) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (ec) return core::VoidResult::fail(io_error("无法创建目录: " + ec.message()));
  fs::path tmp = path;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return core::VoidResult::fail(io_error("无法写入临时文件: " + tmp.string()));
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out) return core::VoidResult::fail(io_error("写入失败: " + tmp.string()));
  }
  fs::remove(path, ec);
  ec.clear();
  fs::rename(tmp, path, ec);
  if (ec) {
    std::error_code cleanup;
    fs::remove(tmp, cleanup);
    return core::VoidResult::fail(io_error("原子重命名失败: " + ec.message()));
  }
  return core::make_void_ok();
}

bool safe_component(const std::string& text) {
  if (text.empty() || text == "." || text == "..") return false;
  for (const char c : text) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    c == '-' || c == '_' || c == '.';
    if (!ok) return false;
  }
  return true;
}

std::string canonical_quotes(const std::vector<market::Quote>& quotes) {
  std::string out;
  for (const auto& q : quotes) {
    out += std::to_string(q.ts);
    out.push_back('|');
    out += q.symbol;
    out.push_back('|');
    out += decimal8(q.last.v);
    out.push_back('|');
    out += decimal8(q.prev_close.v);
    out.push_back('|');
    out += decimal8(q.open.v);
    out.push_back('|');
    out += decimal8(q.high.v);
    out.push_back('|');
    out += decimal8(q.low.v);
    out.push_back('|');
    out += std::to_string(q.volume_lots);
    out.push_back('|');
    out += decimal8(q.turnover.v);
    out.push_back('|');
    out += std::to_string(q.quality);
    out.push_back('\n');
  }
  return out;
}

std::string canonical_symbols(const std::vector<std::string>& symbols) {
  std::string out;
  for (std::size_t i = 0; i < symbols.size(); ++i) {
    if (i != 0) out.push_back(',');
    out += symbols[i];
  }
  return out;
}

}  // namespace

std::string decimal8(core::Decimal value) { return value.to_string(8); }

std::string timeframe_name(market::Timeframe tf) {
  switch (tf) {
    case market::Timeframe::m1: return "m1";
    case market::Timeframe::m5: return "m5";
    case market::Timeframe::m15: return "m15";
    case market::Timeframe::h1: return "h1";
    case market::Timeframe::d1: return "d1";
  }
  return "m1";
}

std::string experiment_dir(const std::string& root, const std::string& experiment_id) {
  return (fs::path(root) / "experiments" / experiment_id).generic_string();
}

ExperimentArchive::ExperimentArchive(std::string root) : root_(std::move(root)) {}

core::Result<StoredExperiment> ExperimentArchive::save(
    const ExperimentMeta& meta, const std::vector<market::Quote>& quotes,
    const strategy::RunResult& run) const {
  const std::string data_fingerprint =
      core::sha256_hex(canonical_quotes(quotes));
  const std::string run_fingerprint = run.fingerprint();

  std::string params_text;
  for (const auto& [key, value] : meta.params) {
    params_text += key;
    params_text.push_back('=');
    params_text += value;
    params_text.push_back(';');
  }

  const std::string comparability_text =
      "data=" + data_fingerprint + "\ninitial_cash=" + decimal8(meta.initial_cash.v) +
      "\nassumptions=" + std::to_string(meta.assumptions.slippage_bps) + "," +
      std::to_string(meta.assumptions.fee_bps) + "," + decimal8(meta.assumptions.min_fee.v) +
      "\n" + rules_text(meta.assumptions.rules) + "timeframe=" + timeframe_name(meta.timeframe) +
      "\nsymbols=" + canonical_symbols(meta.symbols) + "\n";
  const std::string comparability_key = core::sha256_hex(comparability_text).substr(0, 16);

  const std::string canonical =
      "model=" + meta.model + "\nversion=" + meta.model_version + "\nparams=" + params_text +
      "\ninitial_cash=" + decimal8(meta.initial_cash.v) +       "\nassumptions=" +
      std::to_string(meta.assumptions.slippage_bps) + "," +
      std::to_string(meta.assumptions.fee_bps) + "," + decimal8(meta.assumptions.min_fee.v) +
      "\n" + rules_text(meta.assumptions.rules) + "timeframe=" + timeframe_name(meta.timeframe) +
      "\nsymbols=" + canonical_symbols(meta.symbols) + "\ndata=" + data_fingerprint +
      "\nrun=" + run_fingerprint + "\n";
  const std::string experiment_id = core::sha256_hex(canonical).substr(0, 16);

  const fs::path dir = fs::path(experiment_dir(root_, experiment_id));
  std::error_code ec;
  fs::create_directories(dir / "decisions", ec);
  if (ec) {
    return core::Result<StoredExperiment>::fail(io_error("无法创建实验目录: " + ec.message()));
  }

  std::map<std::string, const engine::VirtualFill*> fill_by_decision;
  for (const auto& f : run.fills) fill_by_decision.emplace(f.decision_id, &f);
  std::map<std::string, std::string> rejection_by_decision;
  for (const auto& r : run.rejections) rejection_by_decision.emplace(r.decision_id, r.reason);
  std::map<std::string, const engine::TrainingSample*> sample_by_decision;
  for (const auto& s : run.samples) sample_by_decision.emplace(s.decision_id, &s);
  std::map<std::string, const strategy::DecisionInputSnapshot*> snapshot_by_decision;
  for (const auto& s : run.decision_inputs) snapshot_by_decision.emplace(s.decision_id, &s);

  core::Decimal realized{};
  core::Decimal total_fee{};
  for (const auto& f : run.fills) {
    realized = realized + f.realized_pnl.v;
    total_fee = total_fee + f.fee.v;
  }

  std::string quotes_jsonl;
  for (const auto& q : quotes) {
    append_quote(quotes_jsonl, q);
    quotes_jsonl.push_back('\n');
  }

  std::string decisions_jsonl;
  std::string trades_csv =
      "decision_id,decision_ts,fill_ts,symbol,action,qty,price,fee,realized_pnl\n";
  for (const auto& d : run.decisions) {
    const auto fill_it = fill_by_decision.find(d.decision_id);
    const engine::VirtualFill* fill = fill_it == fill_by_decision.end() ? nullptr : fill_it->second;
    const auto rej_it = rejection_by_decision.find(d.decision_id);
    const std::string* rejection = rej_it == rejection_by_decision.end() ? nullptr : &rej_it->second;
    const auto sample_it = sample_by_decision.find(d.decision_id);
    const std::string* sample_id =
        sample_it == sample_by_decision.end() ? nullptr : &sample_it->second->sample_id;
    const auto snap_it = snapshot_by_decision.find(d.decision_id);
    const strategy::DecisionInputSnapshot* snapshot =
        snap_it == snapshot_by_decision.end() ? nullptr : snap_it->second;

    const std::string record =
        decision_record(meta, experiment_id, d, snapshot, fill, rejection, sample_id);
    decisions_jsonl += record;
    decisions_jsonl.push_back('\n');
    auto written = write_atomic(dir / "decisions" / (d.decision_id + ".json"), record + "\n");
    if (!written.has_value()) return core::Result<StoredExperiment>::fail(written.error());

    if (fill != nullptr) {
      trades_csv += fill->decision_id + "," + std::to_string(fill->decision_ts) + "," +
                    std::to_string(fill->ts) + "," + fill->symbol + "," +
                    std::string(engine::to_string(fill->action)) + "," +
                    std::to_string(fill->qty) + "," + decimal8(fill->price.v) + "," +
                    decimal8(fill->fee.v) + "," + decimal8(fill->realized_pnl.v) + "\n";
    }
  }

  std::string fills_jsonl;
  for (const auto& f : run.fills) {
    fills_jsonl += fill_record(f);
    fills_jsonl.push_back('\n');
  }
  std::string samples_jsonl;
  for (const auto& s : run.samples) {
    samples_jsonl += sample_record(s);
    samples_jsonl.push_back('\n');
  }
  std::string rejections_jsonl;
  for (const auto& r : run.rejections) {
    rejections_jsonl += rejection_record(r);
    rejections_jsonl.push_back('\n');
  }

  std::string experiment_json = "{\"schema_version\":1,\"experiment_id\":";
  append_json_string(experiment_json, experiment_id);
  experiment_json += ",\"comparability_key\":";
  append_json_string(experiment_json, comparability_key);
  experiment_json += ",\"data_fingerprint\":";
  append_json_string(experiment_json, data_fingerprint);
  experiment_json += ",\"lake_fingerprint\":";
  append_json_string(experiment_json, meta.lake_fingerprint);
  experiment_json += ",\"model\":";
  append_json_string(experiment_json, meta.model);
  experiment_json += ",\"model_version\":";
  append_json_string(experiment_json, meta.model_version);
  experiment_json += ",\"params\":";
  append_params(experiment_json, meta.params);
  experiment_json += ",\"initial_cash\":";
  append_json_string(experiment_json, decimal8(meta.initial_cash.v));
  experiment_json += ",\"assumptions\":";
  append_assumptions(experiment_json, meta.assumptions);
  experiment_json += ",\"timeframe\":";
  append_json_string(experiment_json, timeframe_name(meta.timeframe));
  experiment_json += ",\"symbols\":";
  append_symbols(experiment_json, meta.symbols);
  experiment_json += ",\"run_fingerprint\":";
  append_json_string(experiment_json, run_fingerprint);
  experiment_json += ",\"counts\":{\"quotes_processed\":" + std::to_string(run.quotes_processed) +
                     ",\"bars\":" + std::to_string(run.bars.size()) +
                     ",\"decisions\":" + std::to_string(run.decisions.size()) +
                     ",\"fills\":" + std::to_string(run.fills.size()) +
                     ",\"samples\":" + std::to_string(run.samples.size()) +
                     ",\"rejections\":" + std::to_string(run.rejections.size()) +
                     ",\"flagged_quotes\":" + std::to_string(run.flagged_quotes.size()) + "}";
  experiment_json += ",\"result\":{\"final_cash\":";
  append_json_string(experiment_json, decimal8(run.final_cash.v));
  experiment_json += ",\"final_equity\":";
  append_json_string(experiment_json, decimal8(run.final_equity.v));
  experiment_json += ",\"realized_pnl\":";
  append_json_string(experiment_json, decimal8(realized));
  experiment_json += ",\"total_fee\":";
  append_json_string(experiment_json, decimal8(total_fee));
  experiment_json += "},\"files\":[\"decisions/<decision_id>.json\",\"decisions.jsonl\",";
  experiment_json +=
      "\"experiment.json\",\"fills.jsonl\",\"metrics.json\",\"model_state.txt\","
      "\"quality_report.json\",\"quotes.jsonl\",\"rejections.jsonl\",\"samples.jsonl\","
      "\"trades.csv\"]}\n";

  std::string metrics_json = "{\"initial_cash\":";
  append_json_string(metrics_json, decimal8(meta.initial_cash.v));
  metrics_json += ",\"final_cash\":";
  append_json_string(metrics_json, decimal8(run.final_cash.v));
  metrics_json += ",\"final_equity\":";
  append_json_string(metrics_json, decimal8(run.final_equity.v));
  metrics_json += ",\"realized_pnl\":";
  append_json_string(metrics_json, decimal8(realized));
  metrics_json += ",\"total_fee\":";
  append_json_string(metrics_json, decimal8(total_fee));
  metrics_json += ",\"trades\":" + std::to_string(run.fills.size());
  metrics_json += ",\"decisions\":" + std::to_string(run.decisions.size());
  metrics_json += ",\"samples\":" + std::to_string(run.samples.size());
  metrics_json += ",\"rejections\":" + std::to_string(run.rejections.size());
  metrics_json += ",\"bars\":" + std::to_string(run.bars.size());
  metrics_json += ",\"quotes_processed\":" + std::to_string(run.quotes_processed);
  metrics_json += ",\"run_fingerprint\":";
  append_json_string(metrics_json, run_fingerprint);
  metrics_json += ",\"data_fingerprint\":";
  append_json_string(metrics_json, data_fingerprint);
  metrics_json += "}\n";

  std::string quality_report_json = "{\"schema_version\":1,\"total_quotes\":" +
                                    std::to_string(quotes.size()) +
                                    ",\"flagged_quotes\":" +
                                    std::to_string(run.flagged_quotes.size()) +
                                    ",\"flag_counts\":{";
  const std::pair<const char*, market::QualityFlag> flag_names[] = {
      {"duplicate", market::QualityFlag::duplicate},
      {"out_of_order", market::QualityFlag::out_of_order},
      {"stale", market::QualityFlag::stale},
      {"gap", market::QualityFlag::gap},
      {"anomalous_jump", market::QualityFlag::anomalous_jump},
      {"zero_volume", market::QualityFlag::zero_volume},
      {"turnover_saturated", market::QualityFlag::turnover_saturated},
  };
  for (std::size_t i = 0; i < std::size(flag_names); ++i) {
    if (i != 0) quality_report_json.push_back(',');
    std::size_t count = 0;
    for (const auto& q : run.flagged_quotes) {
      if (market::has_flag(q.quality, flag_names[i].second)) ++count;
    }
    if (flag_names[i].second == market::QualityFlag::turnover_saturated) {
      for (const auto& q : quotes) {
        if (market::has_flag(q.quality, market::QualityFlag::turnover_saturated)) ++count;
      }
    }
    quality_report_json += "\"" + std::string(flag_names[i].first) + "\":" + std::to_string(count);
  }
  quality_report_json += "},\"flagged\":[";
  for (std::size_t i = 0; i < run.flagged_quotes.size() && i < 500; ++i) {
    if (i != 0) quality_report_json.push_back(',');
    const auto& q = run.flagged_quotes[i];
    quality_report_json += "{\"ts\":";
    append_json_string(quality_report_json, std::to_string(q.ts));
    quality_report_json += ",\"symbol\":";
    append_json_string(quality_report_json, q.symbol);
    quality_report_json += ",\"quality\":" + std::to_string(q.quality) + "}";
  }
  quality_report_json += "]}\n";

  const std::pair<const char*, const std::string*> files[] = {
      {"quotes.jsonl", &quotes_jsonl},       {"decisions.jsonl", &decisions_jsonl},
      {"fills.jsonl", &fills_jsonl},         {"samples.jsonl", &samples_jsonl},
      {"rejections.jsonl", &rejections_jsonl}, {"trades.csv", &trades_csv},
      {"metrics.json", &metrics_json},       {"experiment.json", &experiment_json},
      {"quality_report.json", &quality_report_json}, {"model_state.txt", &run.final_state},
  };
  for (const auto& [name, content] : files) {
    auto written = write_atomic(dir / name, *content);
    if (!written.has_value()) return core::Result<StoredExperiment>::fail(written.error());
  }

  StoredExperiment stored;
  stored.experiment_id = experiment_id;
  stored.comparability_key = comparability_key;
  stored.data_fingerprint = data_fingerprint;
  stored.run_fingerprint = run_fingerprint;
  stored.dir = dir.generic_string();
  return core::Result<StoredExperiment>::ok(std::move(stored));
}

core::Result<std::string> ExperimentArchive::experiment_json(
    const std::string& experiment_id) const {
  if (!safe_component(experiment_id)) {
    return core::Result<std::string>::fail(
        core::make_error(core::Status::invalid_argument, "非法 experiment_id", __FILE__, __LINE__));
  }
  return read_text(fs::path(experiment_dir(root_, experiment_id)) / "experiment.json");
}

core::Result<std::string> ExperimentArchive::decision_json(
    const std::string& experiment_id, const std::string& decision_id) const {
  if (!safe_component(experiment_id) || !safe_component(decision_id)) {
    return core::Result<std::string>::fail(
        core::make_error(core::Status::invalid_argument, "非法 experiment_id 或 decision_id",
                         __FILE__, __LINE__));
  }
  return read_text(fs::path(experiment_dir(root_, experiment_id)) / "decisions" /
                   (decision_id + ".json"));
}

core::Result<std::string> ExperimentArchive::export_experiment(
    const std::string& experiment_id, const std::string& target_root) const {
  if (!safe_component(experiment_id)) {
    return core::Result<std::string>::fail(
        core::make_error(core::Status::invalid_argument, "非法 experiment_id", __FILE__, __LINE__));
  }
  const fs::path src = fs::path(experiment_dir(root_, experiment_id));
  std::error_code ec;
  if (!fs::is_directory(src, ec)) {
    return core::Result<std::string>::fail(io_error("实验档案不存在: " + experiment_id));
  }
  const fs::path dst = fs::path(target_root) / experiment_id;
  fs::create_directories(dst, ec);
  if (ec) return core::Result<std::string>::fail(io_error("无法创建导出目录: " + ec.message()));
  std::size_t copied = 0;
  for (const auto& entry : fs::recursive_directory_iterator(src, ec)) {
    if (!entry.is_regular_file()) continue;
    const fs::path rel = fs::relative(entry.path(), src);
    const fs::path out = dst / rel;
    std::error_code dir_ec;
    fs::create_directories(out.parent_path(), dir_ec);
    fs::copy_file(entry.path(), out, fs::copy_options::overwrite_existing, dir_ec);
    if (dir_ec) {
      return core::Result<std::string>::fail(
          io_error("导出文件失败: " + rel.generic_string() + " " + dir_ec.message()));
    }
    ++copied;
  }
  if (copied == 0) return core::Result<std::string>::fail(io_error("实验档案为空: " + experiment_id));
  return core::Result<std::string>::ok(dst.generic_string());
}

core::Result<std::size_t> ExperimentArchive::backup(const std::string& out_dir) const {
  const fs::path src = fs::path(root_) / "experiments";
  std::error_code ec;
  if (!fs::is_directory(src, ec)) {
    return core::Result<std::size_t>::fail(io_error("实验档案根目录不存在: " + src.string()));
  }
  const fs::path dst = fs::path(out_dir) / "experiments";
  fs::create_directories(dst, ec);
  if (ec) return core::Result<std::size_t>::fail(io_error("无法创建备份目录: " + ec.message()));
  std::size_t copied = 0;
  for (const auto& entry : fs::recursive_directory_iterator(src, ec)) {
    if (!entry.is_regular_file()) continue;
    const fs::path rel = fs::relative(entry.path(), src);
    const fs::path out = dst / rel;
    std::error_code dir_ec;
    fs::create_directories(out.parent_path(), dir_ec);
    if (!fs::exists(out, dir_ec)) {
      fs::copy_file(entry.path(), out, fs::copy_options::overwrite_existing, dir_ec);
      if (dir_ec) {
        return core::Result<std::size_t>::fail(
            io_error("备份文件失败: " + rel.generic_string() + " " + dir_ec.message()));
      }
      ++copied;
    }
  }
  return core::Result<std::size_t>::ok(copied);
}

}  // namespace qft::archive
