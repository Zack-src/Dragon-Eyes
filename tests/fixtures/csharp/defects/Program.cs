class Program
{
    private int NeverCalled()
    {
        return 1;
    }

    public void Find(Db db, string name)
    {
        db.Query($"SELECT * FROM users WHERE name = '{name}'");
        Process.Start("ping " + name);
        var password = "S3cr3t-Pa55w0rd!";
        try
        {
            db.Close();
        }
        catch (Exception e)
        {
        }
    }

    public bool Deep(bool a, bool b, bool c, bool d, bool e, bool f, bool g)
    {
        if (a)
        {
            if (b)
            {
                if (c)
                {
                    if (d)
                    {
                        if (e)
                        {
                            return f || g;
                        }
                    }
                }
            }
        }
        return false;
    }
}
