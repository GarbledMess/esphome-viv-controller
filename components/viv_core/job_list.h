#pragma once
// The jobs the user has set up on the page: each a line of job text (jobs.h), on or off, with a
// stable id. Ids are never reused, so "job4" in another job keeps meaning the same job when others
// are added or removed.
//
// Pure C++ (no ESPHome headers): the rules are unit-tested on a PC. Storing the list in flash is
// the ESPHome side's job (viv_schedule).

#include <cstdint>
#include <string>
#include <vector>

#include "jobs.h"
#include "list_publisher.h"

namespace esphome::viv_core {

/// Most jobs. Each is stored as its own 260-byte record and runs every second; 32 leaves plenty of
/// room in flash and RAM and is more than a vivarium needs.
static constexpr int MAX_JOBS = 32;

struct JobDef {
  uint16_t id{0};
  std::string text;
  bool enabled{false};
};

class JobList {
 public:
  const std::vector<JobDef> &jobs() const { return this->jobs_; }
  int size() const { return static_cast<int>(this->jobs_.size()); }
  int index_of(uint16_t id) const;
  const JobDef *find(uint16_t id) const;
  std::vector<uint16_t> ids() const;
  /// The job's name (name= in its text), or "Job <id>" if it has none.
  std::string name(uint16_t id) const;
  /// The jobs as other jobs may refer to them (jobs::Limits::jobs).
  std::vector<jobs::Named> named() const;

  /// Why `text` can't be a job ("" if it can): too long, or it doesn't parse with `limits`.
  static std::string check_text(const std::string &text, const jobs::Limits &limits);
  /// Why a job can't be added now ("" if it can): the list is full.
  std::string check_add() const;
  /// Why job `id` can't be removed ("" if it can): another job reads it.
  std::string check_remove(uint16_t id, const jobs::Limits &limits) const;

  /// Adds a job with the next free id (or `j.id`, if it's free: used when loading from flash).
  /// The text isn't checked here (a stored job that no longer parses is kept, showing its error).
  std::string add(JobDef j, uint16_t *id = nullptr);
  std::string set_text(uint16_t id, const std::string &text);
  std::string set_enabled(uint16_t id, bool enabled);
  std::string remove(uint16_t id);

  uint16_t next_id() const { return this->next_id_; }
  void set_next_id(uint16_t id) { this->next_id_ = id; }

  void add_publisher(ListPublisher *p) { this->publishers_.push_back(p); }

 protected:
  JobDef *find_(uint16_t id);
  void notify_(void (ListPublisher::*what)(uint16_t), uint16_t id) const;

  std::vector<JobDef> jobs_;
  uint16_t next_id_{1};
  std::vector<ListPublisher *> publishers_;
};

/// A number that changes when a zone or job is added, removed or renamed: what Home Assistant's
/// per-zone and per-job entities depend on (they're made when the firmware is built, from the
/// lists then). FNV-1a over each item's id and name, zones then jobs.
/// `named`: the heaters and relays given names (their entities are named after them at build);
/// with none, the fingerprint is what it was before they could be named.
uint32_t lists_fingerprint(const std::vector<jobs::Named> &zones, const std::vector<jobs::Named> &jobs,
                           const std::vector<jobs::Named> &named = {});

/// The old fixed job slots, as they were stored: slot n's text and whether it was on.
struct JobSlot {
  std::string text;
  bool enabled{false};
};
/// Puts the slots that held a job into `list`, each keeping its slot number as its id (so "job3"
/// in another job still means the same job). Empty slots are left out. Returns how many it added.
int import_job_slots(JobList &list, const std::vector<JobSlot> &slots);

}  // namespace esphome::viv_core
