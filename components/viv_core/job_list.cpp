#include "job_list.h"

#include <algorithm>

namespace esphome::viv_core {

int JobList::index_of(uint16_t id) const {
  for (size_t i = 0; i < this->jobs_.size(); i++)
    if (this->jobs_[i].id == id)
      return static_cast<int>(i);
  return -1;
}

const JobDef *JobList::find(uint16_t id) const {
  const int i = this->index_of(id);
  return i < 0 ? nullptr : &this->jobs_[static_cast<size_t>(i)];
}

JobDef *JobList::find_(uint16_t id) {
  const int i = this->index_of(id);
  return i < 0 ? nullptr : &this->jobs_[static_cast<size_t>(i)];
}

std::vector<uint16_t> JobList::ids() const {
  std::vector<uint16_t> out;
  out.reserve(this->jobs_.size());
  for (const JobDef &j : this->jobs_)
    out.push_back(j.id);
  return out;
}

std::string JobList::name(uint16_t id) const {
  const JobDef *j = this->find(id);
  std::string n = j == nullptr ? std::string() : jobs::parse_job(j->text).name;
  return n.empty() ? "Job " + std::to_string(id) : n;
}

std::vector<jobs::Named> JobList::named() const {
  std::vector<jobs::Named> out;
  out.reserve(this->jobs_.size());
  for (const JobDef &j : this->jobs_)
    out.push_back({j.id, this->name(j.id)});
  return out;
}

std::string JobList::check_text(const std::string &text, const jobs::Limits &limits) {
  if (text.size() > jobs::MAX_TEXT)
    return "too long: " + std::to_string(jobs::MAX_TEXT) + " characters at most";
  if (text.find_first_not_of(' ') == std::string::npos)
    return "the job is empty";
  const jobs::Job j = jobs::parse_job(text, limits);
  return j.valid ? "" : j.error;
}

std::string JobList::check_add() const {
  if (this->size() >= MAX_JOBS)
    return "there are already " + std::to_string(MAX_JOBS) + " jobs, the most there can be";
  return "";
}

std::string JobList::check_remove(uint16_t id, const jobs::Limits &limits) const {
  if (this->find(id) == nullptr)
    return "there's no such job";
  for (const JobDef &other : this->jobs_)
    if (other.id != id && jobs::reads(jobs::parse_job(other.text, limits), 0, id))
      return this->name(other.id) + " uses it: change that job first";
  return "";
}

std::string JobList::add(JobDef j, uint16_t *id) {
  std::string err = this->check_add();
  if (j.id != 0 && this->find(j.id) != nullptr)
    err = "job id " + std::to_string(j.id) + " is in use";
  if (!err.empty())
    return err;
  if (j.id == 0)
    j.id = this->next_id_;
  if (j.id == 0)
    return "no job ids left";  // 65535 jobs added since the controller was new
  this->next_id_ = std::max<uint16_t>(this->next_id_, static_cast<uint16_t>(j.id + 1));
  this->jobs_.push_back(j);
  if (id != nullptr)
    *id = j.id;
  this->notify_(&ListPublisher::added, j.id);
  return "";
}

std::string JobList::set_text(uint16_t id, const std::string &text) {
  JobDef *j = this->find_(id);
  if (j == nullptr)
    return "there's no such job";
  if (j->text != text) {
    j->text = text;
    this->notify_(&ListPublisher::changed, id);
  }
  return "";
}

std::string JobList::set_enabled(uint16_t id, bool enabled) {
  JobDef *j = this->find_(id);
  if (j == nullptr)
    return "there's no such job";
  if (j->enabled != enabled) {
    j->enabled = enabled;
    this->notify_(&ListPublisher::changed, id);
  }
  return "";
}

std::string JobList::remove(uint16_t id) {
  const int i = this->index_of(id);
  if (i < 0)
    return "there's no such job";
  this->jobs_.erase(this->jobs_.begin() + i);
  this->notify_(&ListPublisher::removed, id);
  return "";
}

void JobList::notify_(void (ListPublisher::*what)(uint16_t), uint16_t id) const {
  for (ListPublisher *p : this->publishers_)
    (p->*what)(id);
}

namespace {
constexpr uint32_t FNV_OFFSET = 2166136261U;
constexpr uint32_t FNV_PRIME = 16777619U;

uint32_t mix(uint32_t h, uint8_t b) { return (h ^ b) * FNV_PRIME; }

uint32_t mix_items(uint32_t h, const std::vector<jobs::Named> &items) {
  for (const jobs::Named &x : items) {
    h = mix(mix(h, static_cast<uint8_t>(x.id & 0xFF)), static_cast<uint8_t>(x.id >> 8));
    for (const char c : x.name)
      h = mix(h, static_cast<uint8_t>(c));
    h = mix(h, 0);  // end of the name
  }
  return mix(h, 0xFF);  // end of the list
}
}  // namespace

uint32_t lists_fingerprint(const std::vector<jobs::Named> &zones, const std::vector<jobs::Named> &jobs,
                           const std::vector<jobs::Named> &named) {
  const uint32_t h = mix_items(mix_items(FNV_OFFSET, zones), jobs);
  return named.empty() ? h : mix_items(h, named);
}

int import_job_slots(JobList &list, const std::vector<JobSlot> &slots) {
  int added = 0;
  for (size_t n = 0; n < slots.size(); n++) {
    if (slots[n].text.find_first_not_of(' ') == std::string::npos)
      continue;
    JobDef j;
    j.id = static_cast<uint16_t>(n + 1);
    j.text = slots[n].text;
    j.enabled = slots[n].enabled;
    if (list.add(j).empty())
      added++;
  }
  // Ids carry on after the last slot, so a job added later never takes a slot number a job
  // text might still name.
  list.set_next_id(std::max<uint16_t>(list.next_id(), static_cast<uint16_t>(slots.size() + 1)));
  return added;
}

}  // namespace esphome::viv_core
