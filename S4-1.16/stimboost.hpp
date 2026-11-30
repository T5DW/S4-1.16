#pragma once
#include <cmath>
namespace stimboost {
inline bool valid(float value) { return std::isfinite(value) && value>=1.1f && value<=3.0f; }
bool available();
void request(float value);
void status();
void apply_pending();
void clear_pending();
}
