#pragma once

#include <string>
#include <vector>

#include "registry.hpp"

namespace geo {

// bug-virtual-destructor
class Shape {
public:
    virtual double area() const = 0;
};

class Named {
public:
    std::string name;
};

class Counted {
public:
    int count = 0;
};

// maint-multiple-inheritance
class Square : public Named, public Counted {
public:
    double area(double side) const { return side * side; }

private:
    std::vector<Named> history_;
};

// bug-rule-of-five
class Buffer {
public:
    Buffer() : data_(new int[4]) {}
    ~Buffer() { delete[] data_; }

private:
    int* data_;
};

}  // namespace geo
