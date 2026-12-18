#pragma once

#include <optional>
#include <iostream>
#include <string>

namespace uitk {

bool userYNQuestion(const std::string& question,
                    std::optional<bool> defaultAnswer=std::nullopt,
                    std::istream& input=std::cin);

bool userExactConfirmPrompt(const std::string& question,
                            const std::string& requiredInput,
                            std::istream& input=std::cin);
}

