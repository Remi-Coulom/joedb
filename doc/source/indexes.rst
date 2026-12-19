Indexes
=======

Indexes speed up lookups and sorting at the cost of slower writes and
additional memory. The compiler generates code to maintain a ``std::map``
for each unique index and a ``std::multimap`` for each non-unique index.

Defining Indexes
----------------

Indexes are defined in the .joedbc configuration file. The syntax is:

.. code-block:: none

  create[_unique]_index <index_name> <table> <field>[,<field>...]

Note that there must be no space around the comma.

For example, the joedb tutorial has these index definitions:

.. literalinclude:: ./tutorial/src/tutorial.joedbc
   :language: joedbc

So, two cities can't have the same name, but two persons can. An update that
would create a duplicate city name will throw an exception.

Using Indexes
-------------

The most universal way to use an index is to directly use the const reference
to the map returned by the ``get_index_of_<index_name>`` function of the
database. The compiler also generates a convenient ``find_<index_name>``
function for finding rows.

Inserting an uninitialized row does not create an index entry. For a
single-column index, the first update of the indexed field creates the entry.

Here is an example with the tutorial database:

.. literalinclude:: ./tutorial/src/index_tutorial.cpp
   :language: c++

And here is its output:

.. literalinclude:: ./tutorial/index_tutorial.out
   :language: none

Handling Unique-Index Errors
----------------------------

If the update of a unique index fails because it would create a duplicate,
then an exception is thrown. The invalid update is not written to the journal,
or the index, but it is stored in memory. If you wish to keep the in-memory
data consistent after such a failure, you must fix the invalid update by
executing a valid one.

Multi-Column Index Update
-------------------------

For a **non-unique index**, updating any indexed field creates or refreshes
the entry using the current values of all indexed fields.

For a **unique index**, only an update to the indexed field with the highest
field ID creates or refreshes the entry and checks uniqueness. This is the
last of the indexed fields added to the table. The order of fields in
``create_unique_index`` determines the sort order and lookup arguments,
but does not affect which field triggers the update.

For example, suppose the table defines ``first_name`` before ``last_name``
and the unique index lists ``last_name,first_name``. Changing ``first_name``
alone leaves the old key in the index. To refresh it, set ``last_name``
after ``first_name``, even if the last name stays the same.
