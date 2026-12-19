#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "job_list.h"

using namespace esphome::viv_core;
using jobs::Limits;

namespace {
struct Heard : ListPublisher {
  std::vector<std::string> said;
  void added(uint16_t id) override { this->said.push_back("added " + std::to_string(id)); }
  void changed(uint16_t id) override { this->said.push_back("changed " + std::to_string(id)); }
  void removed(uint16_t id) override { this->said.push_back("removed " + std::to_string(id)); }
};

JobDef job(const std::string &text, bool enabled = true) {
  JobDef j;
  j.text = text;
  j.enabled = enabled;
  return j;
}
}  // namespace

TEST_CASE("job list: add, edit, enable and remove; ids are never reused") {
  JobList l;
  uint16_t a = 0;
  uint16_t b = 0;
  REQUIRE(l.add(job("name=Lights;run=window;from=08:00;to=20:00;do=aux1"), &a).empty());
  REQUIRE(l.add(job("name=Fan;run=always;do=aux2", false), &b).empty());
  CHECK(a == 1);
  CHECK(b == 2);
  CHECK(l.name(a) == "Lights");
  CHECK(l.set_text(b, "run=always;do=aux3").empty());
  CHECK(l.name(b) == "Job 2");  // no name= in its text
  CHECK(l.set_enabled(b, true).empty());
  CHECK(l.find(b)->enabled);
  REQUIRE(l.remove(a).empty());
  uint16_t c = 0;
  REQUIRE(l.add(job("run=always;do=aux4"), &c).empty());
  CHECK(c == 3);
  CHECK(l.ids() == std::vector<uint16_t>{2, 3});
  CHECK(l.remove(a) == "there's no such job");
}

TEST_CASE("job list: what may be added") {
  JobList l;
  const Limits lim;
  CHECK(JobList::check_text("", lim) == "the job is empty");
  CHECK(JobList::check_text(std::string(300, 'x'), lim) == "too long: 255 characters at most");
  CHECK(JobList::check_text("run=every;every=30;do=aux1", lim).find("for") != std::string::npos);
  CHECK(JobList::check_text("run=always;do=aux1", lim).empty());
  for (int i = 0; i < MAX_JOBS; i++)
    REQUIRE(l.add(job("run=always;do=aux1")).empty());
  CHECK(l.check_add() == "there are already 32 jobs, the most there can be");
  CHECK_FALSE(l.add(job("run=always;do=aux1")).empty());
}

TEST_CASE("job list: a job another job reads can't be removed until that one changes") {
  JobList l;
  uint16_t fog = 0;
  uint16_t fan = 0;
  REQUIRE(l.add(job("name=Fog;run=always;do=aux1"), &fog).empty());
  REQUIRE(l.add(job("name=Fan;run=when;if=job1;do=aux2"), &fan).empty());
  Limits lim;
  lim.jobs = l.named();
  CHECK(l.check_remove(fog, lim) == "Fan uses it: change that job first");
  CHECK(l.check_remove(fan, lim).empty());
  REQUIRE(l.set_text(fan, "name=Fan;run=always;do=aux2").empty());
  CHECK(l.check_remove(fog, lim).empty());
}

TEST_CASE("job list: the old job slots are imported once, each keeping its number as its id") {
  JobList l;
  const std::vector<JobSlot> slots{
      {"name=Lights;run=window;from=08:00;to=20:00;do=aux1", true},
      {"", false},
      {"name=Fog;run=when;if=job1;do=aux2", false},
      {"   ", true},
  };
  CHECK(import_job_slots(l, slots) == 2);
  CHECK(l.ids() == std::vector<uint16_t>{1, 3});
  CHECK(l.find(1)->enabled);
  CHECK_FALSE(l.find(3)->enabled);
  CHECK(l.next_id() == 5);  // past every old slot number
  Limits lim;
  lim.jobs = l.named();
  CHECK(jobs::parse_job(l.find(3)->text, lim).valid);  // "job1" still means Lights
  CHECK(lim.jobs[0].name == "Lights");
}

TEST_CASE("job list: publishers hear of each change") {
  JobList l;
  Heard heard;
  l.add_publisher(&heard);
  uint16_t a = 0;
  REQUIRE(l.add(job("run=always;do=aux1", false), &a).empty());
  REQUIRE(l.set_enabled(a, true).empty());
  REQUIRE(l.set_enabled(a, true).empty());  // no change: nothing said
  REQUIRE(l.set_text(a, "run=always;do=aux2").empty());
  REQUIRE(l.remove(a).empty());
  CHECK(heard.said == std::vector<std::string>{"added 1", "changed 1", "changed 1", "removed 1"});
}

TEST_CASE("jobs engine: follows the list by id, keeping each job's state") {
  jobs::Engine e;
  e.set_ids({1, 2});
  e.set_def(0, "run=always;do=aux1");
  e.set_def(1, "run=when;if=job1;do=aux2");
  e.set_enabled(0, true);
  e.set_enabled(1, true);
  jobs::Engine::Inputs in;
  in.now_ms = 1000;
  e.tick(in);
  in.now_ms = 2000;
  e.tick(in);
  REQUIRE(e.running(0));
  REQUIRE(e.running(1));  // follows job 1
  e.set_ids({5, 1, 2});   // a job added in front (a list loaded in another order)
  CHECK(e.index_of(1) == 1);
  CHECK(e.running(1));
  CHECK(e.running(2));
  CHECK(e.text(1) == "run=always;do=aux1");
  CHECK(e.status(0, 2000) == "Unused");  // the new one has nothing yet
  e.set_ids({2});                        // job 1 removed: job 2 now reads a job that isn't there
  in.now_ms = 3000;
  e.tick(in);
  CHECK_FALSE(e.running(0));
}

TEST_CASE("jobs engine: new limits re-read every job, so one naming a removed zone shows why") {
  jobs::Engine e;
  e.resize(1);
  e.set_def(0, "run=when;if=z3t>30;do=aux1");
  CHECK(e.job(0).valid);
  Limits lim;
  lim.zones = {{1, "Hot end"}, {2, "Cool end"}};
  e.set_limits(lim);
  e.set_def(0, "run=when;if=z3t>30;do=aux1");  // the same text, as the device sets it each second
  CHECK_FALSE(e.job(0).valid);
  CHECK(e.status(0, 0) == "Error: if: e.g. z1h<60, z2t>32, alarm, !job2, ha:sensor.room_temperature<18");
}

TEST_CASE("jobs: a heater's own name in labels") {
  Limits lim;
  lim.zones = {{4, "Basking"}};
  const jobs::Job j = jobs::parse_job("run=when;if=h2>50;do=aux1", lim);
  REQUIRE(j.valid);
  CHECK(jobs::source_name(j, j.src, lim) == "Heater 2 output");
  lim.heater_names = {"Basking lamp", "Cool end mat", "", ""};
  CHECK(jobs::source_name(j, j.src, lim) == "Cool end mat output");
}

TEST_CASE("jobs: zones and jobs by id and by name") {
  Limits lim;
  lim.zones = {{4, "Basking"}};
  lim.jobs = {{9, "Fog"}};
  const jobs::Job j =
      jobs::parse_job("run=when;if=z4t>30;level=z4h:0=0,100=100;do=ha;entity=fan.x;data=percentage={level}", lim);
  REQUIRE(j.valid);
  CHECK(j.src.idx == 4);
  CHECK(jobs::source_name(j, j.src, lim) == "Basking temperature");
  CHECK(jobs::reads(j, 4, 0));
  CHECK_FALSE(jobs::reads(j, 1, 0));
  CHECK_FALSE(jobs::parse_job("run=when;if=z1t>30;do=aux1", lim).valid);
  const jobs::Job k = jobs::parse_job("run=when;if=!job9;do=aux1", lim);
  REQUIRE(k.valid);
  CHECK(jobs::source_name(k, k.src, lim) == "Fog running");
  CHECK(jobs::reads(k, 0, 9));
  CHECK(jobs::parse_job("run=when;if=z4t>30;do=aux1", lim).valid);
  lim.zones = {{12345, "Far"}};
  CHECK(jobs::parse_job("run=when;if=z12345h<60;do=aux1", lim).valid);  // ids past 99
}

TEST_CASE("lists fingerprint: changes with an id or a name, not with anything else") {
  const std::vector<jobs::Named> zones{{1, "Hot end"}, {2, "Cool end"}};
  const std::vector<jobs::Named> jobs_{{1, "Lights"}};
  const uint32_t f = lists_fingerprint(zones, jobs_);
  CHECK(f == lists_fingerprint(zones, jobs_));
  CHECK(f != lists_fingerprint({{1, "Hot end"}, {3, "Cool end"}}, jobs_));
  CHECK(f != lists_fingerprint({{1, "Hot end"}, {2, "Cool side"}}, jobs_));
  CHECK(f != lists_fingerprint(zones, {}));
  CHECK(f != lists_fingerprint({{1, "Hot end"}}, {{2, "Cool end"}, {1, "Lights"}}));  // a zone isn't a job
}

TEST_CASE("jobs: naming a heater or relay changes the lists' fingerprint; no names leaves it as it was") {
  const std::vector<jobs::Named> zones{{1, "Hot end"}};
  const std::vector<jobs::Named> js{{3, "Lights"}};
  const uint32_t before = lists_fingerprint(zones, js);
  CHECK(lists_fingerprint(zones, js, {}) == before);
  const uint32_t named = lists_fingerprint(zones, js, {{1, "Basking lamp"}});
  CHECK(named != before);
  CHECK(lists_fingerprint(zones, js, {{1, "Basking light"}}) != named);
}
