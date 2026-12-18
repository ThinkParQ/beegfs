#include "UiTk.h"
#include "common/toolkit/StringTk.h"


bool uitk::userYNQuestion(const std::string& question,
                          std::optional<bool> defaultAnswer,
                          std::istream& input)
{
   while (true) {
      std::cout << question
                << " ["
                << (defaultAnswer.value_or(false) ? 'Y' : 'y')
                << "/"
                << (defaultAnswer.value_or(true)  ? 'n' : 'N')
                << "] ? " << std::flush;

      // read answer from input stream
      const auto answer = [&input] () {
         std::string answer;
         std::getline(input, answer);
         return StringTk::strToUpper(StringTk::trim(answer));
      }();

      if (answer.empty())
      {
         if (defaultAnswer.has_value())
         {
            return defaultAnswer.value();
         }
         else
         {
            std::cin.clear();
            std::cout << std::endl;
         }
      }

      if ("Y" == answer || "YES" == answer)
         return true;

      if ("N" == answer || "NO" == answer)
         return false;
   }

}

bool uitk::userExactConfirmPrompt(const std::string& question,
                                  const std::string& requiredInput,
                                  std::istream& input)
{
   std::string requiredUpper = StringTk::strToUpper(requiredInput);
   while (true) {
      std::cout << question << "\n\n"
               << "Type \"" << requiredInput << "\" to confirm or \"no\" to abort: " << std::flush;

      std::string answer;
      std::getline(input, answer);
      answer = StringTk::strToUpper(StringTk::trim(answer));
      if (answer == requiredUpper)
         return true;
      if ("N" == answer || "NO" == answer)
         return false;  
   }
}
