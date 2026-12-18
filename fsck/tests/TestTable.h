#ifndef TESTTABLE_H_
#define TESTTABLE_H_

#include <database/Table.h>
#include <toolkit/scoped_ptr.h>
#include "FlatTest.h"

#include <gtest/gtest.h>

class TestTable : public FlatTest
{
   public:
      void SetUp();
      void TearDown();

   protected:
      scoped_ptr<Table<Data> > table;
};

#endif
